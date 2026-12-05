/*!
 * @file        main.cpp
 * @author      mithrendal and Dirk W. Hoffmann, www.dirkwhoffmann.de
 * @copyright   Dirk W. Hoffmann. All rights reserved.
 */

#include <stdio.h>
#include <stdexcept>
#include <vector>
#include "vaconfig.h"
#include "VAmiga.h"
#include "VAmigaTypes.h"
#include "Emulator.h"
#include "Amiga.h"
#include "AmigaTypes.h"
#include "Media/Rom/RomFile.h"
#include "Roms/RomManager.h"
#include "Images/ADF/ADFFile.h"
#include "Images/DMS/DMSFile.h"
#include "Images/EXE/EXEFile.h"
#include "Images/HDF/HDFFile.h"
#include "Media/Snapshot.h"
#include "Images/EADF/EADFFile.h"
#include "Images/ST/STFile.h"
#include "Images/BinaryImage.h"
#include "OtherFile.h"
#include "FileSystems/Amiga/FileSystem.h"

#include <emscripten.h>

#ifdef wasm_worker
#include <emscripten/wasm_worker.h>
#include <emscripten/threading.h>
#endif

using namespace vamiga;
using namespace retro::vault;
namespace util = utl;

constexpr int TPP = sizeof(Texel) / sizeof(u32);

#define RENDER_SOFTWARE 0
#define RENDER_GPU 1
#define RENDER_SHADER 2
u8 render_method = RENDER_SOFTWARE;

#define DISPLAY_NARROW   0
#define DISPLAY_STANDARD 1
#define DISPLAY_WIDER    2
#define DISPLAY_OVERSCAN 3
#define DISPLAY_ADAPTIVE 4
#define DISPLAY_BORDERLESS 5
#define DISPLAY_EXTREME 6
u8 geometry  = DISPLAY_ADAPTIVE;


const char* display_names[] = {"narrow","standard","wider","overscan",
"viewport tracking","borderless","extreme"}; 

bool log_on=false;
bool has_pending_viewport_tracking=false;
bool pending_viewport_tracking=true;


//HRM: In NTSC, the fields are 262, then 263 lines and in PAL, 312, then 313 lines.
//312-50=262
#define PAL_EXTRA_VPIXEL 40 //50

#define PAL_FPS 50.0 //50.080128
#define NTSC_FPS 60.0 //59.94
bool ntsc=false;
double target_fps = PAL_FPS;

extern "C" void wasm_set_display(const char *name);
#ifdef wasm_worker
EM_JS(void, console_log, (const char* str), {
  console.log(UTF8ToString(str));
});
void log_on_main_thread(const char *msg)
{
  console_log(msg);
  //printf("%s",msg);
  //assert(!emscripten_current_thread_is_wasm_worker());
}
void main_log(const char *msg)
{
  //call function on ui thread
  emscripten_wasm_worker_post_function_sig(EMSCRIPTEN_WASM_WORKER_ID_PARENT,(void *) log_on_main_thread, "id", msg);
}
#endif

int clip_width  = 724 * TPP;
int clip_height = 568;
int clip_offset = 0;//HBLANK_MIN*4;//HBLANK_MAX*4; 
int buffer_size = 4096;

bool prevLOF = false;
bool currLOF = false;

int eat_border_width = 0;
int eat_border_height = 0;
int xOff = 12 + eat_border_width;
int yOff = 12 + eat_border_height;
int clipped_width  = HPIXELS*TPP -12 -24 -2*eat_border_width; //392
int clipped_height = VPOS_MAX -12 -24 -2*eat_border_height; //248

int bFullscreen = false;

char *filename = NULL;


bool requested_targetFrameCount_reset=false; 

//unsigned int warp_to_frame=0;
int sum_samples=0;
double last_time = 0.0 ;
double last_time_calibrated = 0.0 ;
unsigned int executed_frame_count=0;
int64_t total_executed_frame_count=0;
double start_time=0;//emscripten_get_now();
unsigned int rendered_frame_count=0;
unsigned int frames=0, seconds=0;

double speed_boost=1.0;
bool vsync = false;
signed vsync_speed=2;
u8 vframes=0;
unsigned long current_frame=100;
unsigned host_refresh_rate=60, last_host_refresh_rate=60;
unsigned host_refresh_count=0;
signed boost_param=100;
void calibrate_boost(signed boost_param);

u16 vstart_min=PAL::VBLANK_CNT;
u16 vstop_max=256;
u16 hstart_min=200;
u16 hstop_max=HPIXELS;

u16 vstart_min_tracking=NTSC::VBLANK_CNT;
u16 vstop_max_tracking=256;
u16 hstart_min_tracking=200;
u16 hstop_max_tracking=HPIXELS;
bool reset_calibration=true;
bool request_to_reset_calibration=false;

void set_viewport_dimensions()
{
//    hstart_min=0; hstop_max=HPIXELS;
    
    auto _vstop_max = vstop_max;
    if(ntsc)
    {
      if(vstop_max > NTSC::VPOS_MAX)
        _vstop_max = NTSC::VPOS_MAX;
    }
    else
    {
     if(vstop_max > PAL::VPOS_MAX) 
        _vstop_max = PAL::VPOS_MAX; //312
    }
 
    if(log_on) printf("calib: set_viewport_dimensions hmin=%d, hmax=%d, vmin=%d, vmax=%d vmax_clipped=%d\n",hstart_min,hstop_max,vstart_min, vstop_max, _vstop_max);

    if(render_method==RENDER_SHADER)
    {
      if(geometry == DISPLAY_ADAPTIVE || geometry == DISPLAY_BORDERLESS)
      {         
        xOff = hstart_min;
        yOff = vstart_min;
        clipped_width = hstop_max-hstart_min;
        clipped_height = _vstop_max-vstart_min;
      } 
    }
    else
    {  
      if(geometry== DISPLAY_ADAPTIVE || geometry == DISPLAY_BORDERLESS)
      {         
        xOff = hstart_min;
        yOff = vstart_min;
        clipped_width = hstop_max-hstart_min;
        clipped_height = _vstop_max-vstart_min;
      }
    }
    if(clipped_height>0 && clipped_width>0)
    {
      EM_ASM({js_set_display($0,$1,$2,$3); scaleVMCanvas();},xOff, yOff, clipped_width*TPP,clipped_height );
    }
}



u16 vstart_min_calib=0;
u16 vstop_max_calib=0;
u16 hstart_min_calib=0;
u16 hstop_max_calib=0;
bool calculate_viewport_dimensions(u32 *texture)
{
#ifdef DEBUG_ME
  printf("pic data = \n");
  //mark corners with a red pixel
  texture[((HPIXELS*vstart_min_tracking) + hstart_min_tracking)*TPP]=0xFF0000FF; 
  texture[((HPIXELS*(vstop_max_tracking-1)) + hstop_max_tracking-1)*TPP]=0xFF0000FF; 

  for(int y=vstart_min_tracking;y<vstop_max_tracking;y++)
  {
    u32 pixel=0;
    u32 lastpixel = 0;
    int lastpixel_cnt=0;
    printf("\nline:%u\n",y);
    for(int x=hstart_min_tracking;x<hstop_max_tracking;x++){
      if(x==hstart_min_tracking)
      {
        lastpixel= texture[(HPIXELS*y + x)*TPP];
        lastpixel_cnt=1;
        continue;
      }
      
      pixel= texture[(HPIXELS*y + x)*TPP];
      if(pixel==lastpixel)
        lastpixel_cnt++;
      else
      {
        if(lastpixel_cnt>1)
        {
//          texture[(HPIXELS*y + x)*TPP]=0xFFFF00FF; //mark repeated pixels in magenta
          printf("%x(%u) ",pixel, lastpixel_cnt);
        }
        else 
          printf("%x ",lastpixel);  
        lastpixel= pixel;
        lastpixel_cnt=1;
      }
    }
    if(lastpixel_cnt>1)
      printf("%x(%u) ",pixel, lastpixel_cnt);

  }
 printf("pic data end \n");
 return false;
#endif 

  if(reset_calibration)
  {
//      printf("reset_calibration vstart%d vstop %d hstart%d hstop%d\n", vstart_min_tracking,vstop_max_tracking, hstart_min_tracking, hstop_max_tracking);
      //first call after new viewport size
      //set start values to the opposite max. borderpos (scan area)  
      vstart_min_calib = vstop_max_tracking; 
      vstop_max_calib = vstart_min_tracking;
      hstart_min_calib = hstop_max_tracking;
      hstop_max_calib = hstart_min_tracking;  
      reset_calibration=false;

  }

  bool pixels_found=false;
  //top border: get vstart_min from texture
  u32 ref_pixel= texture[(HPIXELS*vstart_min_tracking + hstart_min_tracking)*TPP];
//    printf("refpixel:%u\n",ref_pixel);
  for(int y=vstart_min_tracking;y<vstart_min_calib && !pixels_found;y++)
  {
//      printf("\nvstart_line:%u\n",y);
    for(int x=hstart_min_tracking;x<hstop_max_tracking;x++){
      u32 pixel= texture[(HPIXELS*y + x)*TPP];
//        printf("%u:%x ",x,pixel);
      if(ref_pixel != pixel){
        pixels_found=true;
//        printf("\nfirst_pos=%d, vstart_min=%d, vstart_min_track=%d\n",y, vstart_min, vstart_min_tracking);
        vstart_min_calib= y<vstart_min_calib?y:vstart_min_calib;
        break;
      }
    }
  }
  
  //bottom border: get vstop_max from texture
  pixels_found=false;
  ref_pixel= texture[ (HPIXELS*vstop_max_tracking + hstart_min_tracking)*TPP];
    //printf("refpixel:%x\n",ref_pixel);
    //printf("hstart:%u,hstop:%u\n",hstart_min,hstop_max);
  
  for(int y=vstop_max_tracking;y>vstop_max_calib && !pixels_found;y--)
  {
      //printf("\nline:%u\n",y);
    for(int x=hstart_min_tracking;x<hstop_max_tracking;x++){
      u32 pixel= texture[(HPIXELS*y + x)*TPP];
        //printf("%u:%x ",x,pixel);
      if(ref_pixel != pixel){
        pixels_found=true;
        y++; //this line has pixels, so put vstop_max to the next line
       // printf("\ncalib: has pixels last_pos=%d, vstop_max=%d, vstop_max_tracking%d\n",y, vstop_max, vstop_max_tracking);
        vstop_max_calib= y>vstop_max_calib?y:vstop_max_calib;
        break;
      }
    }
  }

  //left border: get hstart_min from texture
  //printf("left border: get hstart_min from texture\n");
  pixels_found=false;
  ref_pixel= texture[ (HPIXELS*vstart_min_tracking + hstart_min_tracking-1)*TPP];
    //printf("refpixel:%x\n",ref_pixel);
  for(int x=hstart_min_tracking-1;x<hstart_min_calib;x++)
  {
      //printf("\nx:%u\n",x);
    for(int y=vstart_min_calib;y<vstop_max_calib && !pixels_found;y++)
    {
      u32 pixel= texture[(HPIXELS*y + x)*TPP];
        //printf("%u:%x ",y,pixel);
      if(ref_pixel != pixel){
        pixels_found=true;
          //printf("\nlast_xpos=%d, hstop_max=%d\n",x, hstop_max);
        hstart_min_calib=x<hstart_min_calib?x:hstart_min_calib;
        break;
      }
    }
  }

  //right border: get hstop_max from texture
  pixels_found=false;
  ref_pixel= texture[ (HPIXELS*vstart_min_tracking + hstop_max_tracking)*TPP];
//  printf("hstop_max_tracking %d\n",hstop_max_tracking);
//  printf("hstop_max_calib %d\n",hstop_max_calib);
//  printf("ref_pixel %d\n",ref_pixel);

  for(int x=hstop_max_tracking;x>hstop_max_calib;x--)
  {
//     printf("\ncol:%u\n",x);
    for(int y=vstart_min_calib;y<vstop_max_calib && !pixels_found;y++)
    {
      u32 pixel= texture[(HPIXELS*y + x)*TPP];
//      printf("%u:%u ",x,pixel);
      if(ref_pixel != pixel){
        pixels_found=true;
        x++; //this line has pixels, so put hstop_max to the next line
//          printf("\nlast_xpos=%d, hstop_max=%d\n",x, hstop_max);
        hstop_max_calib= x>hstop_max_calib?x:hstop_max_calib;
        break;
      }
    }
  }
//  printf("->hstop_max_calib %d\n",hstop_max_calib);

  bool dimensions_changed=false;

  //handdisk start pixel 416, stop pixel 676
  #define HANDSTART_PIXEL 416
  #define HANDSTOP_PIXEL 676


  if(hstart_min_calib > HANDSTART_PIXEL-32)
    hstart_min_calib= HANDSTART_PIXEL-32;
  if(hstop_max_calib < HANDSTOP_PIXEL+32)
    hstop_max_calib= HANDSTOP_PIXEL+32;

  if(hstart_min_calib < hstop_max_calib )
  {
    if(hstart_min!=hstart_min_calib)
    {
      hstart_min=hstart_min_calib;
      dimensions_changed=true;
    }
    if(hstop_max != hstop_max_calib)
    {
      hstop_max = hstop_max_calib;
      dimensions_changed=true;
    }
  }

  if(vstart_min_calib > VPOS_MAX/4)
    vstart_min_calib= VPOS_MAX/4;
  if(vstop_max_calib < 3*VPOS_MAX/4)
    vstop_max_calib= 3*VPOS_MAX/4;

  if(vstart_min_calib< vstop_max_calib)
  {
    if(vstart_min != vstart_min_calib)
    {
      vstart_min=vstart_min_calib;
      dimensions_changed=true;
    }
    if(vstop_max != vstop_max_calib)
    {
      vstop_max=vstop_max_calib;   
      dimensions_changed=true;
    }
 
  }
//  printf("\nCALIBRATED: (%d,%d) (%d,%d) \n",hstart_min, vstart_min, hstop_max, vstop_max);

//  printf("calib dimensions changed=%d\n",dimensions_changed);
  return dimensions_changed;
}


#define MAX_GAP 5
VAmiga *emu=NULL;
u8 executed_since_last_host_frame=0;

// computeFrame() may throw a StateChangeException when the core wants to
// stop emulation in the middle of a frame (e.g. breakpoint, watchpoint or
// beam trap). This wraps computeFrame() and reacts to that request by
// properly transitioning the emulator into the paused state, which also
// posts Msg::PAUSE so the JS UI can update (see MSG_PAUSE handler).
static inline void wasm_compute_frame_safe()
{
  // Mirror Thread::execute()'s guard: don't run any further instructions
  // once the core has (auto-)paused, e.g. due to a breakpoint, watchpoint
  // or beam trap. Without this check, calls already queued from JS
  // (setTimeout(execute_amiga_frame) / loops below) would keep executing
  // instructions even though the core just requested a pause.
  if (!emu->getEmulator().isRunning())
  {
    emu->getEmulator().update();
    return;
  }

  try {
    emu->getEmulator().computeFrame();
  } catch (StateChangeException &) {
    emu->getEmulator().pause();
  }
}

extern "C" void wasm_execute()
{
  wasm_compute_frame_safe(); //execute();
  executed_since_last_host_frame++;
  executed_frame_count++;
  total_executed_frame_count++;
}

// Computes exactly one frame no matter whether the core is currently running.
// Used by the memory viewer's single step and slow motion mode: there the core
// is intentionally paused, but the UI still has to produce fresh frames. The
// isRunning() guard of wasm_compute_frame_safe() must not apply here - it only
// exists to stop the catch-up frames the run loop queues via setTimeout after
// the core paused on its own.
//
// Returns true if the core asked to stop (breakpoint, watchpoint, beam trap,
// ...). Reporting this back is essential: since the core is already paused
// while single stepping, Thread::pause() is a no-op and would neither switch
// state nor post Msg::PAUSE, so the stepping loop in JS could never learn that
// it has to stop.
extern "C" bool wasm_execute_one_frame()
{
  bool trapped = false;
  emu->getEmulator().update(); //apply commands that were queued while being paused
  try {
    emu->getEmulator().computeFrame();
  } catch (StateChangeException &) {

    if (emu->getEmulator().isRunning()) {

      // regular transition RUNNING -> PAUSED, which dispatches the _pause()
      // hooks of all components on its own
      emu->getEmulator().pause();

    } else {

      // The core is already paused, so Thread::pause() would do nothing at all
      // and none of the _pause() hooks would run. Dispatch them explicitly -
      // this is exactly what Emulator::_pause() does. It makes the debugger
      // console print the stop location (DebuggerConsole::_pause() runs
      // "state") and posts Msg::PAUSE, just like a trap hit at normal speed.
      emu->getAmiga().pause();
    }

    // Flush the console output produced above: Msg::RSH_UPDATE is only posted
    // from Amiga::update(). At normal speed the run loop keeps calling update()
    // and picks it up on the next host frame, but stepping stops right here, so
    // the GUI would never learn that there is new RetroShell content.
    emu->getEmulator().update();

    trapped = true;
  }
  executed_since_last_host_frame++;
  executed_frame_count++;
  total_executed_frame_count++;
  return trapped;
}
#ifdef wasm_worker
char wasm_log_buffer[256];
#endif
extern "C" int wasm_draw_one_frame(double now)
//int draw_one_frame_into_SDL(void *thisAmiga, float now) 
{

  //this method is triggered by
  //emscripten_set_main_loop_arg(em_arg_callback_func func, void *arg, int fps, int simulate_infinite_loop) 
  //which is called inside te c64.cpp
  //fps Setting int <=0 (recommended) uses the browser’s requestAnimationFrame mechanism to call the function.

  //The number of callbacks is usually 60 times per second, but will 
  //generally match the display refresh rate in most web browsers as 
  //per W3C recommendation. requestAnimationFrame() 
  
  //double now = emscripten_get_now();  

  double elapsedTimeInSeconds = (now - start_time)/1000.0;
  int64_t targetFrameCount = (int64_t)(elapsedTimeInSeconds * target_fps *speed_boost);
  
  emu->getEmulator().update();

  bool show_stat=true;
  if(emu->isWarping() == true)
  {
    if(log_on) printf("warping at least 25 frames at once ...\n");
    int i=25;
    while(emu->isWarping() == true && i>0)
    {
      wasm_compute_frame_safe();
      i--;
    }
    start_time=now;
    total_executed_frame_count=0;
    targetFrameCount=1;
    show_stat=false;
  }

  if(requested_targetFrameCount_reset)
  {
    start_time=now;
    total_executed_frame_count=0;
    targetFrameCount=1;
    requested_targetFrameCount_reset=false;
  }

  if(show_stat)
  {
    //lost the sync
    if(targetFrameCount-total_executed_frame_count > MAX_GAP)
    {
        if(log_on) {
#ifdef wasm_worker          
          snprintf(wasm_log_buffer,sizeof(wasm_log_buffer),"lost sync target=%lld, total_executed=%lld\n", targetFrameCount, total_executed_frame_count);
          main_log(wasm_log_buffer);
#else
          printf("lost sync target=%lld, total_executed=%lld\n", targetFrameCount, total_executed_frame_count);
#endif
        }
        //reset timer
        //because we are out of sync, we do now skip max_gap-1 emulation frames 
        start_time=now;
        total_executed_frame_count=0;
        targetFrameCount=1;  //we are hoplessly behind but do at least one in this round  
    }
    
    host_refresh_count++;
    if(now-last_time>= 1000.0)
    { 
      double passed_time= now - last_time;
      last_time = now;

      seconds += 1; 
      frames += rendered_frame_count;
      if(log_on) {
#ifdef wasm_worker
       snprintf(wasm_log_buffer,sizeof(wasm_log_buffer),"time[ms]=%.0lf, audio_samples=%d, frames [executed=%u, rendered=%u] avg_fps=%u\n", 
       passed_time, sum_samples, executed_frame_count, rendered_frame_count, frames/seconds);
       main_log(wasm_log_buffer);
#else        
      printf("time[ms]=%.0lf, audio_samples=%d, frames [executed=%u, rendered=%u] avg_fps=%u\n", 
      passed_time, sum_samples, executed_frame_count, rendered_frame_count, frames/seconds);
#endif
      }
      host_refresh_rate=host_refresh_count;
      host_refresh_count=0;
      sum_samples=0; 
      rendered_frame_count=0;
      executed_frame_count=0;
    }
  }

  int behind=0;
  if(vsync)
  {
    //current_frame=0, vsync_speed=-2, vframes=0
    //printf("current_frame=%ld, vsync_speed=%d, vframes=%d\n", current_frame, vsync_speed, vframes); 
    current_frame++;
    
    if(vsync_speed<0)
    {    
      if(current_frame % (vsync_speed*-1) !=0)
      {
//        printf("skip frame %ld\n", current_frame % ((unsigned long)vsync_speed*-1) );
        return -1;
      }
      else{
        wasm_compute_frame_safe();
//        printf("compute_frame \n"); 
        executed_frame_count++;
        total_executed_frame_count++;
      }
    }
    else
    {
      //0 + 0 < 0 -2
      while(current_frame+vframes  < current_frame + vsync_speed)
      {
        wasm_compute_frame_safe();
        //printf("compute_frame \n"); 
        executed_frame_count++;
        total_executed_frame_count++;
        vframes++;
      }
      //printf("\n"); 
      vframes=0;
    }
    //check current frame rate +-1 in case user changed it on host system
    if(abs((long) (host_refresh_rate-last_host_refresh_rate))>1)
    {
      calibrate_boost(boost_param);
      last_host_refresh_rate=host_refresh_rate;
    }
  }
  else
  {
    behind=targetFrameCount-total_executed_frame_count;
    if(behind<=0 && executed_since_last_host_frame==0)
      return -1;   //don't render if ahead of time and everything is already drawn
  }
#ifndef wasm_worker    
  if(behind>0)
  {
    wasm_compute_frame_safe();

    executed_frame_count++;
    total_executed_frame_count++;
    behind--;
  }
#endif
  executed_since_last_host_frame=0;
  rendered_frame_count++;

  if(geometry == DISPLAY_BORDERLESS)
  {
//    printf("calibration count=%f\n",now-last_time_calibrated);
    if(now-last_time_calibrated >= 700.0)
    {  
      last_time_calibrated=now;
      auto stable_ptr = emu->videoPort.getTexture(); 

      bool dimensions_changed=calculate_viewport_dimensions((u32 *)stable_ptr - HBLANK_MIN*4*TPP);
      if(dimensions_changed)
      {
#ifdef wasm_worker
        emscripten_wasm_worker_post_function_v(EMSCRIPTEN_WASM_WORKER_ID_PARENT,set_viewport_dimensions);
#else
        set_viewport_dimensions();
#endif
      }  

      if(request_to_reset_calibration)
      {
        reset_calibration=true;
        request_to_reset_calibration=false;
      }
    }
  }
  return behind;
}


int sample_size=0;


void send_message_to_js(const char * msg)
{
    EM_ASM(
    {
        if (typeof message_handler === 'undefined')
            return;
        message_handler( "MSG_"+UTF8ToString($0) );
    }, msg );    

}


void send_message_to_js_main_thread(const char * msg, long data1, long data2)
{
    EM_ASM(
    {
        if (typeof message_handler === 'undefined')
            return;
        message_handler( "MSG_"+UTF8ToString($0), $1, $2 );
    }, msg, data1, data2 );    

}


void send_message_to_js_with_param(const char * message_as_string, long data1, long data2)
{

    if(log_on)
    {
#ifdef wasm_worker          
      if(emscripten_current_thread_is_wasm_worker())
      {
        snprintf(wasm_log_buffer,sizeof(wasm_log_buffer),"worker: vAmiga message=%s, data1=%ld, data2=%ld\n", message_as_string, data1, data2);
        main_log(wasm_log_buffer);
      }
      else
      {
        printf("main: vAmiga message=%s\n", message_as_string);
      }
#else
      printf("vAmiga message=%s, data1=%ld, data2=%ld\n", message_as_string, data1, data2);
#endif
    }


#ifdef wasm_worker
    if(emscripten_current_thread_is_wasm_worker())
    {
      emscripten_wasm_worker_post_function_sig(EMSCRIPTEN_WASM_WORKER_ID_PARENT,(void*)send_message_to_js_main_thread, "iii", message_as_string, data1, data2);
    }
    else
      send_message_to_js_main_thread(message_as_string, data1, data2);
#else
    send_message_to_js_main_thread(message_as_string, data1, data2);
#endif
}

/*
void send_message_to_js_w(const char * msg, long data1, long data2)
{
    send_message_to_js_main_thread(msg,data1,data2);
}
*/


//bool paused_the_emscripten_main_loop=false;
bool already_run_the_emscripten_main_loop=false;
bool warp_mode=false;
//void theListener(const void * amiga, long type,  int data1, int data2, int data3, int data4){
void theListener(const void * emu, Message msg, std::exception_ptr error){
  if (error) {
    try {
      std::rethrow_exception(error);
    } catch (const std::exception &exception) {
      printf("Core message error: %s\n", exception.what());
    } catch (...) {
      printf("Core message error: unknown exception\n");
    }
  }

  int data1=msg.value;
  int data2=0;
  if(msg.type == Msg::VIEWPORT)
  {
    if(msg.viewport.hstrt==0 && msg.viewport.vstrt==0 && msg.viewport.hstop == 0 && msg.viewport.vstop == 0)
      return;
    hstart_min= msg.viewport.hstrt; 
    vstart_min= msg.viewport.vstrt;
    hstop_max=  msg.viewport.hstop;
    vstop_max=  msg.viewport.vstop;
    /*if(log_on)*/ printf("tracking MSG_VIEWPORT=%d, %d, %d, %d\n",hstart_min, vstart_min, hstop_max, vstop_max); 

    //core v5 reports the horizontal DIW in super-hires units (4 * lores), convert to hires texels
    hstart_min /=2;
    hstop_max /=2;

    hstart_min=hstart_min<(208-48) ? (208-48):hstart_min;
    hstop_max=hstop_max>(HPIXELS+HBLANK_MAX)? (HPIXELS+HBLANK_MAX):hstop_max;

    if(vstart_min < (ntsc ? NTSC::VBLANK_CNT : PAL::VBLANK_CNT)) 
      vstart_min = (ntsc ? NTSC::VBLANK_CNT : PAL::VBLANK_CNT);

    if(ntsc)
    {
      if(vstop_max > NTSC::VPOS_MAX)
        vstop_max = NTSC::VPOS_MAX;
    }
    else
    {
     if(vstop_max > PAL::VPOS_MAX) 
        vstop_max = PAL::VPOS_MAX;
    }

    if(log_on)
    {
#ifdef wasm_worker          
      snprintf(wasm_log_buffer,sizeof(wasm_log_buffer),"tracking MSG_VIEWPORT=%u %u %u %u\n",hstart_min, vstart_min, hstop_max, vstop_max);
      main_log(wasm_log_buffer);
#else
      printf("tracking MSG_VIEWPORT=%u %u %u %u\n",hstart_min, vstart_min, hstop_max, vstop_max);
#endif
    }

    vstart_min_tracking = vstart_min;
    vstop_max_tracking = vstop_max;
    hstart_min_tracking = hstart_min;
    hstop_max_tracking = hstop_max;

#ifdef wasm_worker
    emscripten_wasm_worker_post_function_v(EMSCRIPTEN_WASM_WORKER_ID_PARENT,set_viewport_dimensions);
#else
    set_viewport_dimensions();
#endif

    reset_calibration=true;
  }
  else if(msg.type == Msg::VIDEO_FORMAT)
  {
    if(log_on) printf("video format=%s data1=%d\n",TVEnum::key(TV(msg.value)),data1);

    EM_ASM({use_ntsc_pixel= $0==1?true:false},TV(msg.value) == TV::NTSC);
    wasm_set_display(TV(msg.value) == TV::NTSC? "ntsc":"pal");
    request_to_reset_calibration=true;
  }
  else if(msg.type == Msg::DRIVE_STEP || msg.type == Msg::DRIVE_POLL 
     ||msg.type == Msg::HDR_STEP)
  {
      data1=msg.drive.nr;
      data2=msg.drive.value;
  }
  
  if(msg.type == Msg::DRIVE_SELECT)
  {
  }
  else
  {
    const char *message_as_string =  (const char *)MsgEnum::key(Msg(msg.type));

    if(msg.type == Msg::SER_OUT)
    {
      int byte = ((VAmiga *)emu)->serialPort.readOutgoingByte();
      while(byte>=0)
      {
        send_message_to_js_with_param(message_as_string, byte, data2);
        byte = ((VAmiga *)emu)->serialPort.readOutgoingByte();
      }
    }
    else
    {
      send_message_to_js_with_param(message_as_string, data1, data2);
    }
  }
}




class vAmigaWrapper {
  public:
    VAmiga *emu;

  vAmigaWrapper()
  {
    printf("constructing vAmiga v5.0...\n");
    this->emu = new VAmiga();
  }
  ~vAmigaWrapper()
  {
        printf("closing wrapper");
  }

  void run()
  {
    try { emu->checkReady(); } catch(...) {
      printf("***** put missing rom message\n");
       // amiga->msgQueue.put(ROM_MISSING); 
        EM_ASM({
          setTimeout(function() {message_handler( 'MSG_ROM_MISSING' );}, 0);
        });
    }
    
    printf("wrapper calls run on vAmiga->run() method\n");


    emu->defaults.setFallback(Opt::HDC_CONNECT, false, {0});

    emu->defaults.setFallback(Opt::MON_GAMMA_IN, 430);
    emu->set(Opt::MON_GAMMA_IN, 430); 


    //  wrapper->emu->defaults.setFallback(OPT_FILTER_TYPE, FILTER_NONE);
//  wrapper->emu->set(OPT_FILTER_TYPE, FILTER_NONE);

  // master Volumne
    emu->set(Opt::AUD_VOLL, 100); 
    emu->set(Opt::AUD_VOLR, 100);

  //Volumne
//  wrapper->emu->set(OPT_AUD_VOL0, 100); why did I set it only on channel 0? 
//  wrapper->emu->set(OPT_AUD_PAN0, 0);


  emu->set(Opt::MEM_CHIP_RAM, 512);
  emu->set(Opt::MEM_SLOW_RAM, 512);
  emu->set(Opt::AGNUS_REVISION, (i64)AgnusRevision::OCS);

  // DMA debugger colors from v4fix
  emu->set(Opt::XRAY_COLOR0, 0xFFFF0000);
  emu->set(Opt::XRAY_COLOR1, 0x2196F3FF);
  emu->set(Opt::XRAY_COLOR2, 0x00FF0000);
  emu->set(Opt::XRAY_COLOR3, 0xFF00FF00);
  emu->set(Opt::XRAY_COLOR4, 0xFF8C00FF);
  emu->set(Opt::XRAY_COLOR5, 0x00FFFF00);
  emu->set(Opt::XRAY_COLOR6, 0xFFFFFF00);
  emu->set(Opt::XRAY_COLOR7, 0xFF000000);

  //turn automatic hd mounting off because kick1.2 makes trouble
  emu->set(Opt::HDC_CONNECT, false, /*hd drive*/ {0});

  emu->set(Opt::DRIVE_CONNECT,true, /*df1*/ {1});

  //the logic analyzer is connected by default in core v5 and probes every DMA cycle
  emu->set(Opt::LA_CONNECT, false);

  emu->getEmulator().update();





    printf("waiting on emulator ready in javascript ...\n");
 
  }
};

#ifdef wasm_worker
emscripten_wasm_worker_t worker;

void run_in_worker()
{
//  EM_ASM({console.log("Hello log")});
//  emscripten_wasm_worker_post_function_sig(EMSCRIPTEN_WASM_WORKER_ID_PARENT,(void *) test_success, "id");
  auto behind = wasm_draw_one_frame(emscripten_performance_now());
  while(behind>0)
  {
    emu->execute();
    executed_since_last_host_frame++;
    executed_frame_count++;
    total_executed_frame_count++;
    behind--;
  }
}
#endif

extern "C" bool wasm_is_worker_built()
{
#ifdef wasm_worker
  return true;
#else
  return false;
#endif
}

extern "C" void wasm_worker_run()
{
  #ifdef wasm_worker
    emscripten_wasm_worker_post_function_v(worker, run_in_worker); 
  #endif
}

vAmigaWrapper *wrapper = NULL;
int main(int argc, char** argv) {
#ifdef wasm_worker
  worker = emscripten_malloc_wasm_worker(/*stack size: */2048);
  printf("running on wasm webworker...\n");
#else
  printf("running on main thread...\n");
#endif
  wrapper= new vAmigaWrapper();

  printf("connecting listener to vAmiga message queue...\n");

  const char *startup_stage = "launch";
  try {
      wrapper->emu->launch(wrapper->emu, &theListener);
      startup_stage = "startup viewport configuration";
      if (has_pending_viewport_tracking) {
          wrapper->emu->set(Opt::DENISE_VIEWPORT_TRACKING, pending_viewport_tracking);
          has_pending_viewport_tracking = false;
      }
      startup_stage = "wrapper setup";
      wrapper->run();
  } catch (const std::exception &exception) {
      fprintf(stderr, "vAmiga startup failed during %s: %s\n", startup_stage, exception.what());
      throw;
  } catch (...) {
      fprintf(stderr, "vAmiga startup failed during %s with an unknown exception.\n", startup_stage);
      throw;
  }
  return 0;
}


extern "C" Texel * wasm_pixel_buffer()
{
//  auto stable_ptr = emu->denise.denise->pixelEngine.stablePtr();
  auto stable_ptr = emu->getEmulator().getTexture().pixels.ptr;
  return stable_ptr;
}
extern "C" u32 wasm_frame_info()
{
//  auto &stableBuffer = emu->denise.denise->pixelEngine.getStableBuffer();
  auto &stableBuffer = emu->getEmulator().getTexture();
  u32 info = (u32)stableBuffer.nr;
  info = info<<1;

  if(stableBuffer.prevlof)
    info |= 0x0001;
  
  info = info<<1;
  
  if(stableBuffer.lof)
    info |= 0x0001;
  
  return info;
}


extern "C" int wasm_get_renderer()
{ 
  return render_method;
}

extern "C" int wasm_get_render_width()
{ 
  return clipped_width;
}
extern "C" int wasm_get_render_height()
{ 
  return clipped_height;
}

extern "C" void wasm_set_target_fps(int _target_fps)
{ 
  target_fps=_target_fps;
}


/* emulation of macos mach_absolute_time() function. */
uint64_t mach_absolute_time()
{
    uint64_t nano_now = (uint64_t)(emscripten_get_now()*1000000.0);
    //printf("emsdk_now: %lld\n", nano_now);
    return nano_now; 
}

extern "C" void wasm_key(int code, int pressed)
{
//  printf("wasm_key ( %d, %d ) \n", code, pressed);

  if(pressed==1)
  {
//    wrapper->emu->keyboard.keyboard->pressKey(code);
      wrapper->emu->keyboard.press(KeyCode(code));
  }
  else
  {
    wrapper->emu->keyboard.release(KeyCode(code));
  }
  wrapper->emu->getEmulator().update();

}

extern "C" void wasm_auto_type(int code, int duration, int delay)
{//obsolete
//    if(log_on) printf("auto_type ( %d, %d, %d ) \n", code, duration, delay);
//    wrapper->emu->keyboard.autoType(code, MSEC(duration), MSEC(delay));
}


extern "C" void wasm_schedule_key(int code1, int code2, int pressed, int frame_delay)
{
  if(pressed==1)
  {
//    printf("scheduleKeyPress ( %d, %d, %d ) \n", code1, code2, frame_delay);
    wrapper->emu->keyboard.press(KeyCode(code1));
//    wrapper->emu->keyboard.scheduleKeyPress(*new AmigaKey(code1,code2), frame_delay);
  }
  else
  {
//    printf("scheduleKeyRelease ( %d, %d, %d ) \n", code1, code2, frame_delay);
    wrapper->emu->keyboard.release(KeyCode(code1));
  
  //  wrapper->emu->keyboard.scheduleKeyRelease(*new C64Key(code1,code2), frame_delay);
  }
  wrapper->emu->getEmulator().update();

}


extern "C" int wasm_peek(u32 addr)
{
  if(wrapper == NULL) return 0;
  return wrapper->emu->getMemory().spypeek8<Accessor::CPU>(addr);
}

extern "C" u16 wasm_peek16(u32 addr)
{
  if(wrapper == NULL) return 0;
  return wrapper->emu->getMemory().spypeek16<Accessor::CPU>(addr);
}

extern "C" void wasm_set_bitplane_guess(int on)
{
  if(wrapper == NULL) return;
  auto *ag = &wrapper->emu->getAgnus();
  if(on != 0)
  {
    // Prime the per-line first-pointer table with the invalid marker so lines
    // without bitplane dma are ignored by the guesser from the very first frame
    for(int l=0; l<Agnus::BPL_GUESS_MAX_LINES; l++)
      for(int i=0; i<Agnus::BPL_GUESS_PLANES; i++)
        ag->bplGuessFirstLive[l][i] = ~0u;
  }
  ag->bplGuessEnabled = (on != 0);
}

extern "C" void wasm_set_write_tracking(int on)
{
  if(wrapper == NULL) return;
  wrapper->emu->getMemory().setWriteOwnerTracking(on != 0);
}

extern "C" int wasm_get_write_owner(u32 addr)
{
  if(wrapper == NULL) return 0;
  return wrapper->emu->getMemory().getWriteOwner(addr);
}

// read/write heatmap: expose the raw shadow buffers so the JS memory view can
// read them directly from the wasm heap (much cheaper than one call per cell).
// writeOwner is u8 (0/1/2), writeFrame/readFrame are u16 frame stamps, and
// accessFrame is the current frame counter. a stamp of 0 means "never".
extern "C" u32 wasm_get_write_owner_ptr()
{
  if(wrapper == NULL) return 0;
  auto &v = wrapper->emu->getMemory().writeOwner;
  return v.empty() ? 0 : (u32)(uintptr_t)v.data();
}

extern "C" u32 wasm_get_write_frame_ptr()
{
  if(wrapper == NULL) return 0;
  auto &v = wrapper->emu->getMemory().writeFrame;
  return v.empty() ? 0 : (u32)(uintptr_t)v.data();
}

extern "C" u32 wasm_get_read_frame_ptr()
{
  if(wrapper == NULL) return 0;
  auto &v = wrapper->emu->getMemory().readFrame;
  return v.empty() ? 0 : (u32)(uintptr_t)v.data();
}

extern "C" u32 wasm_get_access_frame()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().accessFrame;
}

extern "C" u32 wasm_get_access_chip_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().chipRamSize();
}

extern "C" u32 wasm_get_access_slow_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().slowRamSize();
}

extern "C" u32 wasm_get_access_fast_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().fastRamSize();
}

extern "C" u32 wasm_get_fast_base()
{
  if(wrapper == NULL) return 0;
  return wrapper->emu->getMemory().fastRamBaseAddr();
}

extern "C" u32 wasm_get_access_mobo_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().moboRamSize();
}

extern "C" u32 wasm_get_access_z3_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().z3RamSize();
}

// start of the motherboard ram (top of $07xxxxxx) or 0 if not present
extern "C" u32 wasm_get_mobo_base()
{
  if(wrapper == NULL) return 0;
  auto &mem = wrapper->emu->getMemory();
  if(mem.moboRamSize() == 0 || !mem.ramsey.isPresent()) return 0;
  return 0x08000000 - (u32)mem.moboRamSize();
}

// autoconfig base of the zorro III ram or 0 if not (yet) mapped
extern "C" u32 wasm_get_z3_base()
{
  if(wrapper == NULL) return 0;
  auto &mem = wrapper->emu->getMemory();
  auto &z3 = mem.z3RamExpansion;
  if(mem.z3RamSize() == 0 || !z3.mappedInRam(z3.getBaseAddr())) return 0;
  return z3.getBaseAddr();
}

// width of the data port in bits (8, 16, 32) the cpu sees at the given address,
// i.e. the same DSACK answer Moira gets for each bus cycle
extern "C" u32 wasm_get_port_width(u32 addr)
{
  if(wrapper == NULL) return 16;
  return 8 * moira::portSize(wrapper->emu->getMemory().dsack(addr));
}

extern "C" u32 wasm_get_rom_size()
{
  if(wrapper == NULL) return 0;
  return (u32)wrapper->emu->getMemory().kickRomSize();
}

char wasm_bitplane_areas_result[4096];
extern "C" const char* wasm_get_bitplane_areas()
{
  // Derive the bitplane areas from the measured per-scanline start pointers
  // (bplGuessFirst). For each plane we scan for runs of scanlines that advance
  // by a constant delta; that delta is the real line stride (visible bytes +
  // modulo), independent of the BPLxMOD registers. This stays correct even for
  // demos that reload bplpt every line via the copper/cpu, where the modulo
  // register is meaningless. The reported modulo is stride - 2*words.
  wasm_bitplane_areas_result[0] = 0;
  if(wrapper == NULL) return wasm_bitplane_areas_result;
  auto *ag = &wrapper->emu->getAgnus();

  constexpr int MAX_LINES = Agnus::BPL_GUESS_MAX_LINES;
  constexpr int MAX_CHUNKS_PER_PLANE = 8;
  constexpr u32 INVALID = ~0u;

  std::string s;
  char b[96];
  for(int p=0; p<Agnus::BPL_GUESS_PLANES; p++)
  {
    int words = (int)ag->bplGuessWords[p];
    if(words <= 0) continue;

    int y = 0, emitted = 0;
    while(y < MAX_LINES-2 && emitted < MAX_CHUNKS_PER_PLANE)
    {
      u32 v0 = ag->bplGuessFirst[y][p];
      u32 v1 = ag->bplGuessFirst[y+1][p];
      u32 v2 = ag->bplGuessFirst[y+2][p];
      if(v0 == INVALID || v1 == INVALID || v2 == INVALID) { y++; continue; }

      long delta  = (long)v1 - (long)v0;
      long deltaN = (long)v2 - (long)v1;
      if(delta == 0 || delta != deltaN) { y++; continue; }

      // Extend the run while the constant delta holds
      int h = 1;
      while(y+h < MAX_LINES &&
            ag->bplGuessFirst[y+h][p]   != INVALID &&
            ag->bplGuessFirst[y+h-1][p] != INVALID &&
            (long)ag->bplGuessFirst[y+h][p] - (long)ag->bplGuessFirst[y+h-1][p] == delta)
      {
        h++;
      }

      u32 start = v0;
      long stride = delta;
      if(stride < 0) { start = (u32)((long)start + delta * h); stride = -stride; }

      /* Take the word count from inside this run instead of the frame-wide
       * maximum. A single odd scanline elsewhere in the frame (mode switch,
       * split screen, menu bar) would otherwise widen every reported area.
       * The middle of the run is sampled, which avoids the partial first and
       * last lines of an area.
       */
      int planeWords = (int)ag->bplGuessWordsPerLine[y + h/2][p];
      if(planeWords <= 0) planeWords = words;

      /* An interlaced frame covers one field only, so the measured stride
       * spans two picture rows: both fields are interleaved in one buffer.
       * Halving it yields the real row width and doubles the height. This is
       * only applied when the stride really has room for two rows, so screens
       * that keep each field in its own buffer stay untouched.
       */
      long rowBytes = stride;
      int lines = h;
      if(ag->bplGuessLace && stride >= 2*(long)planeWords)
      {
        rowBytes = stride / 2;
        lines = 2 * h;
      }

      /* AGA fetches whole 32/64 bit chunks (FMODE), so a scanline can cover
       * more words than the picture row holds. The surplus is clipped by the
       * display window and taken back by a negative modulo, so it must not
       * count towards the width.
       */
      if(2*(long)planeWords > rowBytes) planeWords = (int)(rowBytes / 2);

      int mod = (int)rowBytes - 2*planeWords;

      u32 end = start + (u32)stride * (u32)h;
      snprintf(b, sizeof b, "%d,%u,%u,%d,%u,%u;",
               p, start, end, mod, (unsigned)planeWords, (unsigned)lines);
      s += b;
      emitted++;
      y += h;
    }
  }

  strncpy(wasm_bitplane_areas_result, s.c_str(), sizeof(wasm_bitplane_areas_result)-1);
  wasm_bitplane_areas_result[sizeof(wasm_bitplane_areas_result)-1] = 0;
  return wasm_bitplane_areas_result;
}

extern "C" void wasm_poke(u32 addr, u8 value)
{
  if(wrapper == NULL) return;
  wrapper->emu->getMemory().poke8<Accessor::CPU>(addr, value);
}



char wasm_pull_user_snapshot_file_json_result[255];


extern "C" bool wasm_has_disk(const char *drive_name)
{
  if(strcmp(drive_name,"df0") == 0)
  {
    return wrapper->emu->df0.getInfo().hasDisk;
  }
  else if(strcmp(drive_name,"df1") == 0)
  {
    return wrapper->emu->df1.getInfo().hasDisk;
  }
  else if(strcmp(drive_name,"df2") == 0)
  {
    return wrapper->emu->df2.getInfo().hasDisk;
  }
  else if(strcmp(drive_name,"df3") == 0)
  {
    return wrapper->emu->df3.getInfo().hasDisk;
  }
  else if (strcmp(drive_name,"dh0") == 0)
  {
    return wrapper->emu->hd0.getInfo().hasDisk;
  }
  else if (strcmp(drive_name,"dh1") == 0)
  {
    return wrapper->emu->hd1.getInfo().hasDisk;
  }
  else if (strcmp(drive_name,"dh2") == 0)
  {
    return wrapper->emu->hd2.getInfo().hasDisk;
  }
  else if (strcmp(drive_name,"dh3") == 0)
  {
    return wrapper->emu->hd3.getInfo().hasDisk;
  }

  return false;
}

void eject_harddisk(int drive)
{
    auto runs = wrapper->emu->isRunning();
    wrapper->emu->powerOff();wrapper->emu->getEmulator().update();
    wrapper->emu->set(Opt::HDC_CONNECT, false, /*hd drive*/ {drive});
    wrapper->emu->powerOn();
    if(runs) wrapper->emu->run();
}


extern "C" void wasm_eject_disk(const char *drive_name)
{
  if(strcmp(drive_name,"df0") == 0)
  {
    if(wrapper->emu->df0.getInfo().hasDisk)
      wrapper->emu->df0.ejectDisk();
  }
  else if(strcmp(drive_name,"df1") == 0)
  {
    if(wrapper->emu->df1.getInfo().hasDisk)
      wrapper->emu->df1.ejectDisk();
  }
  else if(strcmp(drive_name,"df2") == 0)
  {
    if(wrapper->emu->df2.getInfo().hasDisk)
      wrapper->emu->df2.ejectDisk();
  }
  else if(strcmp(drive_name,"df3") == 0)
  {
    if(wrapper->emu->df3.getInfo().hasDisk)
      wrapper->emu->df3.ejectDisk();
  }
  else if (strcmp(drive_name,"dh0") == 0)
  {
    if(wrapper->emu->hd0.getInfo().hasDisk)
    {
      eject_harddisk(0);
    }
  }
  else if (strcmp(drive_name,"dh1") == 0)
  {
    if(wrapper->emu->hd1.getInfo().hasDisk)
    {
      eject_harddisk(1);
    }
  }
  else if (strcmp(drive_name,"dh2") == 0)
  {
    if(wrapper->emu->hd2.getInfo().hasDisk)
    {
      eject_harddisk(2);
    }
  }
  else if (strcmp(drive_name,"dh3") == 0)
  {
    if(wrapper->emu->hd3.getInfo().hasDisk)
    {
      eject_harddisk(3);
    }
  }

}

BinaryImage *export_disk=NULL;
extern "C" void wasm_delete_disk()
{
  if(export_disk!=NULL)
  {
    delete export_disk;
    export_disk=NULL;
    if(log_on) printf("disk memory deleted\n");
  }
}



extern "C" char* wasm_export_as_folder(const char *drive_name,  const char *path)
{
  HardDrive *hd=NULL;
  if (strcmp(drive_name,"dh0") == 0)
  {
    hd = &wrapper->emu->hd0.getDrive();
  }
  else if (strcmp(drive_name,"dh1") == 0)
  {
    hd = &wrapper->emu->hd1.getDrive();
  }
  else if (strcmp(drive_name,"dh2") == 0)
  {
    hd = &wrapper->emu->hd2.getDrive();
  }
  else if (strcmp(drive_name,"dh3") == 0)
  {
    hd = &wrapper->emu->hd3.getDrive();
  }

  if (hd != NULL && hd->cacheInfo().hasDisk && hd->numPartitions() > 0)
  {
    try
    {
      const auto &partition = hd->getPartitionDescriptor(0);
      Volume volume(*hd, partition.range());
      amiga::FileSystem fs(volume);
      fs.exporter.exportFiles(path);
      auto hd_name = fs.stat().name;
      sprintf(wasm_pull_user_snapshot_file_json_result, "%s",hd_name.c_str());
      return wasm_pull_user_snapshot_file_json_result;
    }
    catch (const std::exception& e) {
      printf("Error exporting hard drive to folder - %s\n",e.what());
      EM_ASM(
      {
        alert(`Error exporting hard drive to folder - ${UTF8ToString($0)}`);
      }, e.what());    
    }
  }
  sprintf(wasm_pull_user_snapshot_file_json_result, "{\"error\":\"No hard drive found\"}");
  return wasm_pull_user_snapshot_file_json_result;
}

static ADFFile *
export_floppy_disk(FloppyDrive &drive)
{
  if (!drive.disk) return nullptr;

  auto *image = new ADFFile(drive.disk->diameter, drive.disk->density);
  drive.disk->decodeDisk(*image);
  return image;
}

extern "C" char* wasm_export_disk(const char *drive_name, u16 capacity_in_mb=10, const char *hd_name="vAmiga HDF")
{
  wasm_delete_disk();
  sprintf(wasm_pull_user_snapshot_file_json_result, "{\"size\": 0 }");

  if(strcmp(drive_name,"df0") == 0)
  {
    if(!wrapper->emu->df0.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = export_floppy_disk(wrapper->emu->getAmiga().df0);
  }
  else if(strcmp(drive_name,"df1") == 0)
  {
    if(!wrapper->emu->df1.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = export_floppy_disk(wrapper->emu->getAmiga().df1);
  }
  else if(strcmp(drive_name,"df2") == 0)
  {
    if(!wrapper->emu->df2.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = export_floppy_disk(wrapper->emu->getAmiga().df2);
  }
  else if(strcmp(drive_name,"df3") == 0)
  {
    if(!wrapper->emu->df3.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = export_floppy_disk(wrapper->emu->getAmiga().df3);
  }
  else if (strcmp(drive_name,"dh0") == 0)
  {
    if(!wrapper->emu->hd0.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = new HDFFile(wrapper->emu->hd0.getDrive());
  }
  else if (strcmp(drive_name,"dh1") == 0)
  {
    if(!wrapper->emu->hd1.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = new HDFFile(wrapper->emu->hd1.getDrive());
  }
  else if (strcmp(drive_name,"dh2") == 0)
  {
    if(!wrapper->emu->hd2.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = new HDFFile(wrapper->emu->hd2.getDrive());
  }
  else if (strcmp(drive_name,"dh3") == 0)
  {
    if(!wrapper->emu->hd3.getInfo().hasDisk)
    {
      return wasm_pull_user_snapshot_file_json_result;
    }
    export_disk = new HDFFile(wrapper->emu->hd3.getDrive());
  }
  else if (strcmp(drive_name,"/imported_hd") == 0)
  {
    try {
      auto drive = std::make_unique<HardDrive>(wrapper->emu->getAmiga(), -1);

      drive->setOption(Opt::HDR_MEM_LIMIT, capacity_in_mb);
      drive->init(i64(capacity_in_mb) << 20);
      drive->format(amiga::FSFormat::FFS, amiga::FSName(hd_name));
      drive->importFolder("/imported_hd");
      export_disk = new HDFFile(*drive);
    } catch (const std::exception& e) {
      printf("Error importing into hard drive - %s\n", e.what());
      EM_ASM(
      {
        alert(`Error importing into hard drive - ${UTF8ToString($0)}`);
      }, e.what());
    }

  }

  if (export_disk == nullptr) return wasm_pull_user_snapshot_file_json_result;
  auto data = export_disk->byteView(0, export_disk->getSize());
  sprintf(wasm_pull_user_snapshot_file_json_result, "{\"address\":%lu, \"size\": %lu }",
    (unsigned long)(uintptr_t)data.data(), (unsigned long)data.size());

  printf("return => %s\n",wasm_pull_user_snapshot_file_json_result);

  return wasm_pull_user_snapshot_file_json_result;
}


std::unique_ptr<Snapshot> snapshot;
extern "C" void wasm_delete_user_snapshot()
{
//  printf("request to free user_snapshot memory\n");

  if(snapshot)
  {
    snapshot.reset();
    if(log_on) printf("freed user_snapshot memory\n");
  }
}

extern "C" char* wasm_take_user_snapshot()
{
  try{
    printf("wasm_pull_user_snapshot_file\n");

    wasm_delete_user_snapshot();
    snapshot = wrapper->emu->amiga.takeSnapshot(utl::Compressor::NONE);

  //  printf("got snapshot %u.%u.%u\n", snapshot->getHeader()->major,snapshot->getHeader()->minor,snapshot->getHeader()->subminor );
    u8 *data = reinterpret_cast<u8 *>(snapshot->getHeader());

    printf("data header bytes= %x, %x, %x\n", data[0],data[1],data[2]);
  



    sprintf(wasm_pull_user_snapshot_file_json_result, "{\"address\":%lu, \"size\": %lu, \"width\": %lu, \"height\":%lu }",
    (unsigned long)data,//snapshot->getData(), 
    snapshot->getSize(),
    snapshot->previewImageSize().first,
    snapshot->previewImageSize().second
    );
    printf("return => %s\n",wasm_pull_user_snapshot_file_json_result);

    return wasm_pull_user_snapshot_file_json_result;
  } catch (const std::exception& e) {
    printf("Error taking user snapshot - %s\n",e.what());
    EM_ASM(
    {
      alert(`Error taking user snapshot - ${UTF8ToString($0)}`);
    }, e.what());    
  }
  return wasm_pull_user_snapshot_file_json_result;
  
}


float sound_buffer[16384 * 2];
extern "C" float* wasm_get_sound_buffer_address()
{
  return sound_buffer;
}

extern "C" EMSCRIPTEN_KEEPALIVE float wasm_get_audio_buffer_fill_level()
{
  const auto metrics = wrapper->emu->audioPort.getMetrics();
  return float(metrics.fillLevel);
}

extern "C" unsigned wasm_copy_into_sound_buffer()
{
  constexpr unsigned frames_per_buffer = 1024;
  auto copied = wrapper->emu->audioPort.copyStereo(
    sound_buffer,
    sound_buffer + frames_per_buffer,
    frames_per_buffer);

  /*
  static unsigned audio_log_countdown = 0;
  float peak = 0.0f;
  double sum_squares = 0.0;
  for (unsigned i = 0; i < unsigned(copied); i++) {
    float left = sound_buffer[i];
    float right = sound_buffer[frames_per_buffer + i];
    peak = std::max(peak, std::abs(left));
    peak = std::max(peak, std::abs(right));
    sum_squares += double(left) * left + double(right) * right;
  }
  if (audio_log_countdown == 0) {
    double rms = copied > 0 ? std::sqrt(sum_squares / (2.0 * copied)) : 0.0;
    printf("Audio debug: copied %u frames; peak=%g RMS=%g\n",
           unsigned(copied), double(peak), rms);
    audio_log_countdown = 255;
  } else {
    audio_log_countdown--;
  }
  */

  sum_samples += unsigned(copied);
  // copyStereo zero-pads an underflow, so JS can always consume the full block.
  return frames_per_buffer;
}


extern "C" void wasm_set_warp(unsigned on)
{
  wrapper->emu->set(Opt::AMIGA_WARP_MODE,(i64) (on == 1 ?Warp::AUTO:Warp::NEVER)); 
  wrapper->emu->getEmulator().update();
}

extern "C" void wasm_set_manual_warp(unsigned on)
{
  on == 1 ? wrapper->emu->warpOn(1) : wrapper->emu->warpOff(1);
  wrapper->emu->getEmulator().update();
}


extern "C" bool wasm_is_warping()
{
  return wrapper->emu->isWarping();
}



void set_viewport_tracking(bool enabled)
{
  if (wrapper && wrapper->emu->getEmulator().isLaunched()) {
    wrapper->emu->set(Opt::DENISE_VIEWPORT_TRACKING, enabled);
  } else {
    pending_viewport_tracking = enabled;
    has_pending_viewport_tracking = true;
  }
}

extern "C" void wasm_set_display(const char *name)
{
  if(log_on) printf("wasm_set_display('%s')\n",name);

  if( strcmp(name,"ntsc") == 0)
  {
    name= display_names[geometry];
    if(log_on) printf("resetting new display %s\n",name);
    if(!ntsc)
    {
      if(log_on) printf("was not yet ntsc\n");

      if(wrapper->emu->get(Opt::AMIGA_VIDEO_FORMAT)!= (i64)TV::NTSC)
      {
        if(log_on) printf("was not yet ntsc so we have to configure it\n");
        wrapper->emu->set(Opt::AMIGA_VIDEO_FORMAT, (i64)TV::NTSC);
      }
      target_fps=NTSC_FPS;
      total_executed_frame_count=0;
      ntsc=true;
    }
  }
  else if( strcmp(name,"pal") == 0)
  {
    name= display_names[geometry];
    if(log_on) printf("resetting  new display %s\n",name);
    if(ntsc)
    {
      if(log_on) printf("was not yet PAL\n");
      if(wrapper->emu->get(Opt::AMIGA_VIDEO_FORMAT)!=(i64) TV::PAL)
      {
        if(log_on) printf("was not yet PAL so we have to configure it\n");
        wrapper->emu->set(Opt::AMIGA_VIDEO_FORMAT, (i64)TV::PAL);
      }
      target_fps=PAL_FPS;
      total_executed_frame_count=0;
      ntsc=false;
    }
  }
  else if( strcmp(name,"") == 0)
  {
    name= display_names[geometry];
    if(log_on) printf("reset display=%s\n",name);
  }


  if( strcmp(name,"adaptive") == 0 || 
      strcmp(name,"auto") == 0 || 
      strcmp(name,"viewport tracking") == 0)
  {
    geometry=DISPLAY_ADAPTIVE;
    set_viewport_tracking(true);
  }
  else if( strcmp(name,"borderless") == 0)
  {
    geometry=DISPLAY_BORDERLESS;
    set_viewport_tracking(true);
    return;
  }
  else if( strcmp(name,"narrow") == 0)
  {
    set_viewport_tracking(false);
    geometry=DISPLAY_NARROW;
    xOff=252 + 4;
    yOff=PAL::VBLANK_CNT +16;
    clipped_width=HPIXELS-xOff - 8;   
    //clipped_height=312-yOff -2*24 -2; 
    clipped_height=(3*clipped_width/4 +(ntsc?0:32) /*32 due to PAL?*/)/2 & 0xfffe;
    if(ntsc){clipped_height-=PAL_EXTRA_VPIXEL;}
  }
  else if( strcmp(name,"standard") == 0)
  {
    set_viewport_tracking(false);
  
    geometry=DISPLAY_STANDARD;
    xOff=208+HBLANK_MAX;
    yOff=PAL::VBLANK_CNT +10;
    clipped_width=HPIXELS-xOff;
//    clipped_height=312-yOff -2*4  ;
//    clipped_height=(4*clipped_width/5 )/2 & 0xfffe;
    clipped_height=(3*clipped_width/4 +(ntsc?0:32) /*32 due to PAL?*/)/2 & 0xfffe;
    if(ntsc){clipped_height-=PAL_EXTRA_VPIXEL-10;}
  }
  else if( strcmp(name,"wider") == 0)
  {
    set_viewport_tracking(false);
  
    geometry=DISPLAY_WIDER;
    xOff=208+ HBLANK_MAX/2;
    yOff=PAL::VBLANK_CNT + 2;
    clipped_width=(HPIXELS+HBLANK_MAX/2 )-xOff;
//    clipped_height=312-yOff -2*2;
    clipped_height=(3*clipped_width/4 +(ntsc?0:32) /*32 due to PAL?*/)/2 & 0xfffe;
    if(ntsc){clipped_height-=PAL_EXTRA_VPIXEL-8;}
  }
  else if( strcmp(name,"overscan") == 0)
  {
    set_viewport_tracking(false);
  
    geometry=DISPLAY_OVERSCAN;

    xOff=208; //208 is first pixel in dpaint iv,overscan=max
    yOff=PAL::VBLANK_CNT; //must be even
    clipped_width=(HPIXELS+HBLANK_MAX)-xOff;
    //clipped_height=312-yOff; //must be even
    clipped_height=(3*clipped_width/4 +(ntsc?0:24) /*32 due to PAL?*/)/2 & 0xfffe;
    if(ntsc){clipped_height-=PAL_EXTRA_VPIXEL;}
  } 
  else if( strcmp(name,"extreme") == 0)
  {
    set_viewport_tracking(false);
  
    geometry=DISPLAY_EXTREME;

    xOff=208-48; //208 is first pixel in dpaint iv,overscan=max
    yOff=ntsc?NTSC::VBLANK_CNT:PAL::VBLANK_CNT; //must be even
    clipped_width=(HPIXELS+HBLANK_MAX)-xOff;
    //clipped_height=312-yOff; //must be even
    if(ntsc)
    {
      clipped_height=(NTSC::VPOS_MAX - yOff) & 0xfffe;
    }
    else
    {
      clipped_height=(PAL::VPOS_MAX - yOff) & 0xfffe;
    }
  }
  
  if(log_on) printf("width=%d, height=%d, ratio=%f\n", clipped_width, clipped_height, (float)clipped_width/(float)clipped_height);

  EM_ASM({js_set_display($0,$1,$2,$3); scaleVMCanvas();},xOff, yOff, clipped_width*TPP,clipped_height );
}

std::unique_ptr<FloppyDisk> load_disk(const char* filename, u8 *blob, long len)
{
  printf("file content starts with %.*s\n",8, blob );

  const auto extension = utl::lowercased(fs::path(filename).extension().string());

  if (len >= 4 && memcmp(blob, "DMS!", 4) == 0) {
    printf("%s - Loading DMS file\n", filename);
    DMSFile dms{blob, len};
    return std::make_unique<FloppyDisk>(dms);
  }

  if (strcmp((char*)blob, "UAE--ADF")==0 || strcmp((char*)blob, "UAE-1ADF")==0) {
      printf("compatible extadf\n");
      EADFFile ext{blob, len};
      return std::make_unique<FloppyDisk>(ext);
  }

  if (extension == ".adf") {
    printf("%s - Loading ADF file\n", filename);
    ADFFile adf{blob, len};
    return std::make_unique<FloppyDisk>(adf);
  }

  if (extension == ".adz") {
    printf("%s - Loading ADZ file\n", filename);
    ADFFile adf;
    adf.init(blob, len, ADFFile::compressorFor(filename));
    return std::make_unique<FloppyDisk>(adf);
  }

  if (extension == ".exe") {
    printf("%s - Loading EXE file\n", filename);
    EXEFile exe{blob, len};
    return std::make_unique<FloppyDisk>(exe);
  }
  if (extension == ".st") {
    printf("%s - Loading ST file\n", filename);
    STFile st{blob, len};
    return std::make_unique<FloppyDisk>(st);
  }
  if (OtherFile::isCompatible(filename)) {
    if(len > 1710000)
    { 
      EM_ASM(
      {
        alert(`Error loading ${UTF8ToString($0)} to disk - sorry, only files below 1.71MB can be mounted as disk.`);
      }, filename);
    }
    else {
      printf("%s - import as disk\n", filename);
      OtherFile other{filename,blob, len};
      return std::make_unique<FloppyDisk>(other);
    }
  }
  return {};
}


extern "C" const void wasm_mem_patch(u32 amiga_mem_address, u8 *blob, isize len)
{
  printf("wasm_mem_patch addr=0x%x, len=%ld, header bytes= %x, %x, %x\n", amiga_mem_address, len, blob[0],blob[1],blob[2]);
  if(wrapper == NULL) return;

  wrapper->emu->getMemory().patch(amiga_mem_address, blob, len);
  return;
}

string
extractSuffix(const string &s)
{
    auto idx = s.rfind('.');
    auto pos = idx != string::npos ? idx + 1 : 0;
    auto len = string::npos;
    return s.substr(pos, len);
}

static char wasm_load_error_result[512];

static const char *
save_wasm_load_error(const std::exception &exception)
{
    snprintf(wasm_load_error_result, sizeof(wasm_load_error_result), "%s", exception.what());
    return wasm_load_error_result;
}

extern "C" const char* _wasm_loadFile(char* name, u8 *blob, long len, u8 drive_number)
{
  printf("load drive=%d, file=%s len=%ld, header bytes= %x, %x, %x\n", drive_number, name, len, blob[0],blob[1],blob[2]);
  filename=name;
  const auto extension = utl::lowercased(fs::path(filename).extension().string());
  if(wrapper == NULL)
  {
    return "";
  }
  try{
    if (auto disk = load_disk(name, blob, len)) {
      if(drive_number>0)
      {//configure correct disk drive type (df0 does only accept DD, no HD)
        wrapper->emu->set(Opt::DRIVE_TYPE, (i64)(disk->density==Density::DD? FloppyDriveType::DD_35:FloppyDriveType::HD_35), {drive_number} );
        wrapper->emu->getEmulator().update();
      }

      if(drive_number==0){
        if(disk->density == Density::DD)
        {
          wrapper->emu->getAmiga().df0.swapDisk(std::move(disk));
        }
        else
          EM_ASM(
          {
            let_drive_select_stay_open=true;
            alert(`'${UTF8ToString($0)}' is a HD disk which is not compatible with df0. AmigaOS only supports DD disks in df0, please mount disk in df1 - df3, which beside DD also support HD disks.`);
          }, filename);
      }
      else if(drive_number==1)
        wrapper->emu->getAmiga().df1.swapDisk(std::move(disk));
      else if(drive_number==2)
        wrapper->emu->getAmiga().df2.swapDisk(std::move(disk));
      else if(drive_number==3)
        wrapper->emu->getAmiga().df3.swapDisk(std::move(disk));

      return "";
    }
  } catch (const std::exception& e) {
    printf("Error loading %s - %s\n", filename, e.what());
    EM_ASM(
    {
      alert(`Error loading ${UTF8ToString($0)} - ${UTF8ToString($1)}`);
    }, filename, e.what());    
  }

  if (extension == ".hdz" || extension == ".hdf")
  {
    printf("is hdf/hdz\n");

    std::unique_ptr<HDFFile> hdf;
    try {
      hdf = std::make_unique<HDFFile>();
      hdf->init(blob, len, HDFFile::compressorFor(filename));
    } catch (const std::exception &exception) {
      printf("Failed to create HDF image file %s\n", name);
      printf("%s\n", exception.what());
      EM_ASM(
      {
        alert(`${UTF8ToString($0)}`);
      }, exception.what());
      return save_wasm_load_error(exception);
    }

    auto *hard_drive = &wrapper->emu->hd0.getDrive();
    if(drive_number==1)
    {
      hard_drive = &wrapper->emu->hd1.getDrive();
    }
    else if(drive_number==2)
    {
      hard_drive = &wrapper->emu->hd2.getDrive();
    }
    else if(drive_number==3)
    {
      hard_drive = &wrapper->emu->hd3.getDrive();
    }

    try
    {
        hard_drive->init(std::move(hdf));
        if(!hard_drive->cacheInfo().hasDisk)
        {
          throw std::runtime_error("Failed to attach hard drive image");
        }
    }
    catch(const std::exception &exception) {
      printf("Failed to init HDF image file %s\n", name);
      EM_ASM(
      {
        alert(`${UTF8ToString($0)}`);
      }, exception.what());
      return save_wasm_load_error(exception);
    }

    wrapper->emu->powerOff(); wrapper->emu->getEmulator().update();
    wrapper->emu->set(Opt::HDC_CONNECT, true, {drive_number});
    wrapper->emu->getEmulator().update();
    wrapper->emu->powerOn(); //does set emu in paused mode
    wrapper->emu->run(); //needed otherwise core will stay muted if it was paused
    wrapper->emu->getEmulator().update();
    return "";
  }
  bool file_still_unprocessed=true;
  if (len >= 6 && memcmp(blob, "VASNAP", 6) == 0 && extension != ".rom")
  {  
    try
    {
      if(log_on) printf("try to build Snapshot\n");
      Snapshot *file = new Snapshot(blob, len);      
      printf("isSnapshot\n");
      wrapper->emu->amiga.loadSnapshot(*file);
      file_still_unprocessed=false;
      delete file;
//      wasm_set_display(wrapper->emu->agnus.isNTSC()?"ntsc":"pal");

/*      if(geometry==DISPLAY_BORDERLESS || geometry == DISPLAY_ADAPTIVE)
      {//it must determine the viewport again, i.e. we need a new message for calibration
        //enforce this by calling
        wrapper->emu->set(OPT_VIEWPORT_TRACKING, true); 
      }
*/
      printf("run snapshot at %f Hz, isPAL=%d\n", target_fps, !ntsc);
    }
    catch(std::exception &exception) {
      printf("Snapshot error: %s\n", exception.what());
    }
  }

  if(file_still_unprocessed && extractSuffix(filename)=="rom_file")
  {
    bool wasRunnable = true;
    try { wrapper->emu->checkReady(); } catch(...) { wasRunnable=false; }

    RomFile *rom = NULL;
    try
    {
      printf("try to build RomFile\n");
      rom = new RomFile(blob, len);
    }
    catch(std::exception &exception) {
      printf("Failed to read ROM image file %s\n", name);
      printf("%s\n", exception.what());
      return save_wasm_load_error(exception);
    }

    if(wrapper->emu->isPoweredOn())
    {
      wrapper->emu->powerOff(); wrapper->emu->getEmulator().update();
    }

    // If this is an AROS kickstart, ensure at least 1 MB total RAM is
    // available before loading. Otherwise the ROM load can overflow the
    // available memory.
    {
      u32 crc = rom->crc32();
      auto traits = RomManager::shared().resolveCRC32(crc);
      bool is_aros = traits && traits->title &&
                     strcmp(traits->title, "AROS Kickstart replacement") == 0;
      if (is_aros) {
        long chip = (long)wrapper->emu->get(Opt::MEM_CHIP_RAM);
        long slow = (long)wrapper->emu->get(Opt::MEM_SLOW_RAM);
        long fast = (long)wrapper->emu->get(Opt::MEM_FAST_RAM);
        if (chip + slow + fast < 1024) {
          long additional = 1024 - (chip + slow + fast);
          long new_fast = fast + 512;
          if (new_fast < fast + additional) new_fast = fast + additional;
          const long fast_options[] = {0, 256, 512, 1024, 2048, 8192};
          long chosen = new_fast;
          for (size_t i = 0; i < sizeof(fast_options)/sizeof(fast_options[0]); ++i) {
            if (fast_options[i] >= new_fast) { chosen = fast_options[i]; break; }
          }
          wrapper->emu->set(Opt::MEM_FAST_RAM, chosen);
          wrapper->emu->getEmulator().update();
        }
      }
    }

//    wrapper->emu->suspend();
    try { 
      wrapper->emu->mem.loadRom(blob, len);
      
      printf("Loaded ROM image %s. %s\n", name, wrapper->emu->mem.getRomTraits().title);
      if(strncmp("EmuTOS",wrapper->emu->mem.getRomTraits().title,strlen("EmuTOS"))==0)
      {
        printf("detected EmuTOS rom, setting drive speed to -1\n");
        wrapper->emu->set(Opt::DC_SPEED, -1);
      }
/*      wrapper->emu->set(OPT_HDC_CONNECT,
        //hd drive
        0, 
        //enable if not AROS
        strcmp(wrapper->emu->mem.romTitle(),"AROS Kickstart replacement")!=0
      );
*/
    }  
    catch(std::exception &exception) {
      printf("Failed to flash ROM image %s.\n", name);
      printf("%s\n", exception.what());
      return save_wasm_load_error(exception);
    }
    const char *rom_type="rom";
    try
    {
        bool is_ready_now = true;
        try { wrapper->emu->checkReady(); } catch(...) { is_ready_now=false; }

        if (!wasRunnable && is_ready_now)
        {
          printf("was not runnable is ready now (rom)\n");
          wrapper->emu->powerOn();
        
          //wrapper->emu->putMessage(MSG_READY_TO_RUN);
          const char* ready_msg= "READY_TO_RUN";
          printf("sending ready message %s.\n", ready_msg);
          send_message_to_js(ready_msg);    
        }

        delete rom;
        wrapper->emu->powerOn();
        wrapper->emu->run();
    }    
    catch(std::exception &exception) {
      printf("%s\n", exception.what());
    } 

    return rom_type;    
  }
  
  if(file_still_unprocessed && extractSuffix(filename)=="rom_ext_file")
  {
    bool wasRunnable = true;
    try { wrapper->emu->checkReady(); } catch(...) { wasRunnable=false; }

    RomFile *rom = NULL;
    try
    {
      printf("try to build RomFile\n");
      rom = new RomFile(blob, len);
    }
    catch(std::exception &exception) {
      printf("Failed to read ROM_EXT image file %s\n", name);
      printf("%s\n", exception.what());
      return save_wasm_load_error(exception);
    }

    auto was_running = wrapper->emu->isRunning();
    if(wrapper->emu->isPoweredOn())
    {
      wrapper->emu->powerOff(); wrapper->emu->getEmulator().update();
    }
    //wrapper->emu->suspend();
    try { 
      wrapper->emu->mem.loadExt(blob, len);
      
      printf("Loaded ROM_EXT image %s.\n", name);
      
    }  
    catch(std::exception &exception) {
      printf("Failed to flash ROM_EXT image %s.\n", name);
      printf("%s\n", exception.what());
    }
  

    bool is_ready_now = true;
    try { wrapper->emu->checkReady(); } catch(...) { is_ready_now=false; }

    if (!wasRunnable && is_ready_now)
    {
      printf("was not runnable is ready now (romext)\n");
      wrapper->emu->powerOn();

       //wrapper->emu->putMessage(MSG_READY_TO_RUN);
      const char* ready_msg= "READY_TO_RUN";
      printf("sending ready message %s.\n", ready_msg);
      send_message_to_js(ready_msg);    
    }

    const char *rom_type="rom_ext";
    delete rom;
    wrapper->emu->powerOn();
    if(was_running) wrapper->emu->run();
    return rom_type;    
  }

  return "";
}


extern "C" const char* wasm_loadFile(char* name, u8 *blob, long len, u8 drive_number)
{
  try
  {
    return _wasm_loadFile(name, blob, len, drive_number);
  }
  catch (const std::exception& e) {
    EM_ASM(
    {
      alert(`Error loading ${UTF8ToString($0)} - ${UTF8ToString($1)}`);
    }, name, e.what());    
  }
  return "";
}

extern "C" void wasm_reset()
{
  wrapper->emu->hardReset();
}


extern "C" void wasm_halt()
{
  printf("wasm_halt\n");
  wrapper->emu->pause();

//  printf("emscripten_pause_main_loop() at MSG_PAUSE\n");
//  paused_the_emscripten_main_loop=true;
  //emscripten_pause_main_loop();
//  printf("after emscripten_set_main_loop_arg() at MSG_RUN\n");

}

extern "C" void wasm_run()
{
  if(log_on) printf("wasm_run\n");
  
  if(log_on) printf("is running = %u\n",wrapper->emu->isRunning());

  wrapper->emu->run();
  emu=wrapper->emu;
/*
  if(paused_the_emscripten_main_loop || already_run_the_emscripten_main_loop)
  {
    if(log_on) printf("emscripten_resume_main_loop at MSG_RUN %u, %u\n", paused_the_emscripten_main_loop, already_run_the_emscripten_main_loop);
//    emscripten_resume_main_loop();
  }
  else
  {
    if(log_on) printf("emscripten_set_main_loop_arg() at MSG_RUN %u, %u\n", paused_the_emscripten_main_loop, already_run_the_emscripten_main_loop);
    already_run_the_emscripten_main_loop=true;
    thisAmiga=wrapper->emu;
    //emscripten_set_main_loop_arg(draw_one_frame_into_SDL, (void *)wrapper->emu, 0, 1);
    if(log_on) printf("after emscripten_set_main_loop_arg() at MSG_RUN\n");
  }
*/
}


extern "C" void wasm_mouse(int port, int x, int y)
{
  //printf("wasm_mouse port%d x=%d, y=%d\n", port, x, y);

  /*if(port==1)
    wrapper->emu->controlPort1.mouse->setDxDy(x,y); 
  else if(port==2)
    wrapper->emu->controlPort2.mouse->setDxDy(x,y);
  */
  wrapper->emu->put(Cmd::MOUSE_MOVE_REL, CoordCmd(port-1, x, y));
}

extern "C" void wasm_mouse_button(int port, int button_id, int pressed)
{ 
    if(button_id==1)
      wrapper->emu->put(Cmd::MOUSE_BUTTON, GamePadCmd(port-1, (pressed==1?GamePadAction::PRESS_LEFT:GamePadAction::RELEASE_LEFT)));
      //wrapper->emu->put(CMD_MOUSE_EVENT, GamePadCmd(port-1,(pressed==1?PRESS_LEFT:RELEASE_LEFT)));
    else if(button_id==2)
    wrapper->emu->put(Cmd::MOUSE_BUTTON, GamePadCmd(port-1, (pressed==1?GamePadAction::PRESS_MIDDLE:GamePadAction::RELEASE_MIDDLE)));
    //      wrapper->emu->put(CMD_MOUSE_EVENT, GamePadCmd(port-1,(pressed==1?PRESS_MIDDLE:RELEASE_MIDDLE)));
    else if(button_id==3)
    //      wrapper->emu->put(CMD_MOUSE_EVENT, GamePadCmd(port-1,(pressed==1?PRESS_RIGHT:RELEASE_RIGHT)));
    wrapper->emu->put(Cmd::MOUSE_BUTTON, GamePadCmd(port-1, (pressed==1?GamePadAction::PRESS_RIGHT:GamePadAction::RELEASE_RIGHT)));

}

extern "C" void wasm_joystick(char* port_plus_event)
{
//    printf("wasm_joystick event=%s\n", port_plus_event);
  /*
  from javascript
    // port, o == oben, r == rechts, ..., f == feuer
    //states = '1', '1o', '1or', '1r', '1ur', '1u', '1ul', '1l', '1ol' 
    //states mit feuer = '1f', '1of', '1orf', '1rf', '1urf', ...
  */
/*
outgoing
PULL_UP
PRESS_FIRE

RELEASE_X
RELEASE_Y
RELEASE_XY
RELEASE_FIRE
*/
  char joyport = port_plus_event[0];
  char* event  = port_plus_event+1;

  GamePadAction code;
  if( strcmp(event,"PULL_UP") == 0)
  {
    code = GamePadAction::PULL_UP;
  }
  else if( strcmp(event,"PULL_LEFT") == 0)
  {
    code = GamePadAction::PULL_LEFT;
  }
  else if( strcmp(event,"PULL_DOWN") == 0)
  {
    code = GamePadAction::PULL_DOWN;
  }
  else if( strcmp(event,"PULL_RIGHT") == 0)
  {
    code = GamePadAction::PULL_RIGHT;
  }
  else if( strcmp(event,"PRESS_FIRE") == 0)
  {
    code = GamePadAction::PRESS_FIRE;
  }
  else if( strcmp(event,"PRESS_FIRE2") == 0)
  {
    code = GamePadAction::PRESS_FIRE2;
  }
  else if( strcmp(event,"PRESS_FIRE3") == 0)
  {
    code = GamePadAction::PRESS_FIRE3;
  }
  else if( strcmp(event,"RELEASE_XY") == 0)
  {
    code = GamePadAction::RELEASE_XY;
  }
  else if( strcmp(event,"RELEASE_X") == 0)
  {
    code = GamePadAction::RELEASE_X;
  }
  else if( strcmp(event,"RELEASE_Y") == 0)
  {
    code = GamePadAction::RELEASE_Y;
  }
  else if( strcmp(event,"RELEASE_FIRE") == 0)
  {
    code = GamePadAction::RELEASE_FIRE;
  }
  else if( strcmp(event,"RELEASE_FIRE2") == 0)
  {
    code = GamePadAction::RELEASE_FIRE2;
  }
  else if( strcmp(event,"RELEASE_FIRE3") == 0)
  {
    code = GamePadAction::RELEASE_FIRE3;
  }
  else
  {
    return;    
  }

  if(joyport == '1')
  {
    wrapper->emu->controlPort1.joystick.trigger(code);
  }
  else if(joyport == '2')
  {
    wrapper->emu->controlPort2.joystick.trigger(code);
  }

}

char buffer[50];
extern "C" char* wasm_sprite_info()
{
  if(!wrapper->emu->isTracking())
  {
    wrapper->emu->trackOn(6);
  }
//   wrapper->emu->setInspectionTarget(INSPECTION_DENISE, MSEC(250));
//   wrapper->emu->denise.debugger.recordSprite(0);

   const auto &info = wrapper->emu->denise.getCachedInfo();

   sprintf(buffer, "%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu", 
     info.sprite[0].hstrt*2,
     info.sprite[0].vstrt,
     info.sprite[1].hstrt*2,
     info.sprite[1].vstrt,
     info.sprite[2].hstrt*2,
     info.sprite[2].vstrt,
     info.sprite[3].hstrt*2,
     info.sprite[3].vstrt,
     info.sprite[4].hstrt*2,
     info.sprite[4].vstrt,
     info.sprite[5].hstrt*2,
     info.sprite[5].vstrt,
     info.sprite[6].hstrt*2,
     info.sprite[6].vstrt,
     info.sprite[7].hstrt*2,
     info.sprite[7].vstrt
     );  

   return buffer;
}


extern "C" void wasm_cut_layers(unsigned cut_layers)
{
//  wrapper->emu->set(OPT_HIDDEN_SPRITES, 0x100 | (SPR0|SPR1|SPR2|SPR3|SPR4|SPR5|SPR6|SPR7)); 
  wrapper->emu->set(Opt::DENISE_HIDDEN_LAYERS, cut_layers); 
}



std::string json_result;

static void
append_json_string(std::string &json, const char *value)
{
  static const char hex[] = "0123456789abcdef";

  json += '"';
  if (value) {
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; p++) {
      switch (*p) {
        case '"': json += "\\\""; break;
        case '\\': json += "\\\\"; break;
        case '\b': json += "\\b"; break;
        case '\f': json += "\\f"; break;
        case '\n': json += "\\n"; break;
        case '\r': json += "\\r"; break;
        case '\t': json += "\\t"; break;
        default:
          if (*p < 0x20) {
            json += "\\u00";
            json += hex[*p >> 4];
            json += hex[*p & 0x0F];
          } else {
            json += static_cast<char>(*p);
          }
      }
    }
  }
  json += '"';
}

extern "C" const char* wasm_rom_info()
{
  const auto romTraits = wrapper->emu->mem.getRomTraits();
  const auto extTraits = wrapper->emu->mem.getExtTraits();
  const auto romReleased = RomDateToString(romTraits.released);
  const auto extReleased = RomDateToString(extTraits.released);

  json_result = "{\"hasRom\":";
  append_json_string(json_result, wrapper->emu->getMemory().hasRom() ? "true" : "false");
  json_result += ",\"hasExt\":";
  append_json_string(json_result, wrapper->emu->getMemory().hasExt() ? "true" : "false");
  json_result += ",\"romTitle\":";
  append_json_string(json_result, romTraits.title);
  json_result += ",\"romVersion\":";
  append_json_string(json_result, romTraits.revision);
  json_result += ",\"romReleased\":";
  append_json_string(json_result, romReleased.c_str());
  json_result += ",\"extTitle\":";
  append_json_string(json_result, extTraits.title);
  json_result += ",\"extVersion\":";
  append_json_string(json_result, extTraits.revision);
  json_result += ",\"extReleased\":";
  append_json_string(json_result, extReleased.c_str());
  json_result += "}";

  printf("rom crc=%x, ext crc=%x\n", wrapper->emu->mem.getRomTraits().crc, wrapper->emu->mem.getExtTraits().crc);

/*
  printf("%s, %s, %s, %s\n",      wrapper->emu->mem.romTitle(),
    wrapper->emu->mem.romVersion(),
    wrapper->emu->mem.romReleased(),
    ""
//    wrapper->emu->mem.romModel()
  );
*/
  return json_result.c_str();
}

extern "C" const char* wasm_rom_classify(u8 *blob, u32 len)
{
  constexpr u32 identifierOffset = 0x18;
  constexpr u32 labelOffset = 0x1C;
  constexpr u32 labelSize = 64;

  const auto traits = Memory::getRomTraits(utl::Hashable::crc32(blob, len));
  const auto released = RomDateToString(traits.released);
  const char *title = traits.title;
  const char *revision = traits.revision;

  if (len >= labelOffset + labelSize &&
      std::memcmp(blob + identifierOffset, "KSS!", 4) == 0 &&
      std::memchr(blob + labelOffset, '\0', labelSize)) {
    title = "KickSlopStart";
    revision = reinterpret_cast<const char *>(blob + labelOffset);
  }

  json_result = "{\"title\":";
  append_json_string(json_result, title);
  json_result += ",\"version\":";
  append_json_string(json_result, revision);
  json_result += ",\"released\":";
  append_json_string(json_result, released.c_str());
  json_result += "}";
  return json_result.c_str();
}

extern "C" const char* wasm_get_core_version()
{
  json_result = wrapper->emu->version();
  return json_result.c_str();
}



extern "C" void wasm_set_color_palette(char* palette)
{

  if( strcmp(palette,"color") == 0)
  {
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::COLOR);
  }
  else if( strcmp(palette,"directRGB") == 0)
  {
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::RGB);
  }
  else if( strcmp(palette,"black white") == 0)
  { 
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::BLACK_WHITE); 
  }
  else if( strcmp(palette,"paper white") == 0)
  { 
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::PAPER_WHITE); 
  }
  else if( strcmp(palette,"green") == 0)
  { 
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::GREEN); 
  }
  else if( strcmp(palette,"amber") == 0)
  { 
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::AMBER); 
  }
  else if( strcmp(palette,"sepia") == 0)
  { 
    wrapper->emu->set(Opt::MON_PALETTE, (i64)Palette::SEPIA); 
  }

}


extern "C" u64 wasm_get_cpu_cycles()
{
  return wrapper->emu->getCPU().getClock();
}

char config_result[512];
extern "C" const char* wasm_power_on(unsigned power_on)
{
  sprintf(config_result,"");
  try{
    bool was_powered_on=wrapper->emu->isPoweredOn();
    if(power_on == 1 && !was_powered_on)
    {
        wrapper->emu->powerOn();
        wrapper->emu->run();
        wrapper->emu->getEmulator().update();
    }
    else if(power_on == 0 && was_powered_on)
    {
        wrapper->emu->powerOff();wrapper->emu->getEmulator().update();
    }
  }  
  catch(std::exception &exception) {
    sprintf(config_result,"%s", exception.what());
  }
  return config_result; 
}


extern "C" void wasm_set_sample_rate(unsigned sample_rate)
{
    printf("set paula.muxer to freq= %d\n", sample_rate);

    wrapper->emu->set(Opt::HOST_SAMPLE_RATE,sample_rate);
    wrapper->emu->getEmulator().update();
    auto got_sample_rate=wrapper->emu->get(Opt::HOST_SAMPLE_RATE);

    printf("amiga.host.getSampleRate()==%lld\n", got_sample_rate);
}



extern "C" i32 wasm_get_config_item(char* item_name, unsigned data)
{  
  if(strcmp(item_name,"DRIVE_CONNECT") == 0 )
  {
    return wrapper->emu->get(Opt::DRIVE_CONNECT,data);
  }
  else
  {
    return wrapper->emu->get(Opt(utl::parseEnum <OptEnum>(std::string(item_name))));
  }
}

extern "C" const char* wasm_configure_key(char* option, char* _value)
{
  sprintf(config_result, "");
  auto value = std::string(_value);
  if(log_on) printf("wasm_configure_key %s = %s\n", option, value.c_str());

  try {
    const std::string prefix = "DEBUG_CHANNEL";
    const std::string name(option);
    if (name.compare(0, prefix.size(), prefix) != 0) {
      throw std::invalid_argument("Unknown debug channel");
    }

    const auto channel = utl::parseNum(name.substr(prefix.size()));
    if (channel < 0 || channel > 7) {
      throw std::invalid_argument("Debug channel must be in the range 0...7");
    }

    wrapper->emu->set(Opt::XRAY_MODE, (i64)XRayMode::DMA);
    wrapper->emu->set(Opt::XRAY_OVERLAY, true);
    wrapper->emu->set(
      static_cast<Opt>(static_cast<long>(Opt::XRAY_DMA_CHANNEL0) + channel),
      utl::parseBool(value));
    wrapper->emu->getEmulator().update();
  }
  catch(std::exception &exception) {
    printf("unknown key %s = %s\n", option, value.c_str());
    sprintf(config_result, "%s", exception.what());
  }
  return config_result; 
}



void calibrate_boost(signed boost_param){
      if(boost_param >4)
        return;
      vsync_speed=boost_param;
      unsigned boost = boost_param<0 ?
        host_refresh_rate / (boost_param*-1)
        :
        host_refresh_rate * (boost_param);
      vframes=0;
      speed_boost= ((double)boost / target_fps /*which is PAL_FPS or NTSC_FPS */);
      unsigned speed_boost_param=(unsigned)(speed_boost*100);
      printf("host_refresh_rate=%d, boost=%d, speed_boost=%lf, speed_param=%d\n",host_refresh_rate, boost, speed_boost, speed_boost_param);
      
      wrapper->emu->set(Opt::AMIGA_SPEED_BOOST,speed_boost_param );
      
      EM_ASM({$("#host_fps").html(`${$0} Hz`)},
        vsync_speed <0 ? host_refresh_rate/(vsync_speed*-1) : host_refresh_rate*vsync_speed );
}

extern "C" const char* wasm_configure(char* option, char* _value)
{  
  sprintf(config_result,""); 
  auto value = std::string(_value);
  if(log_on) printf("wasm_configure %s = %s\n", option, value.c_str());

  if(strcmp(option,"warp_to_frame") == 0 )
  {
    auto warp_to_frame= util::parseNum(value);
    wrapper->emu->set(Opt::AMIGA_WARP_BOOT, warp_to_frame/(wrapper->emu->getAgnus().isPAL()?50:60));
    wrapper->emu->getEmulator().update();
    wrapper->emu->softReset(); //agnus.reset() schedules warp_off therefore we have to reset here after changing warp_boot 
    return config_result;
  }
  else if(strcmp(option,"log_on") == 0 )
  {
    log_on= util::parseBool(value);
    return config_result;
  }
  else if(strcmp(option,"floppy_drive_count") == 0 )
  {
    auto df_count= util::parseNum(value);
    int i=0;
    while(i<df_count)
    {
      wrapper->emu->set(Opt::DRIVE_CONNECT, true, {i});
      i++;
    }
    while(i<4)
    {
      wrapper->emu->set(Opt::DRIVE_CONNECT, false, {i});
      i++;
    }
    wrapper->emu->getEmulator().update();
    return config_result;
  }

  bool was_powered_on=wrapper->emu->isPoweredOn();
  bool was_running =wrapper->emu->isRunning();


  bool must_be_off= strcmp(option,"AGNUS_REVISION") == 0 || 
                    strcmp(option,"DENISE_REVISION") == 0 ||
                    strcmp(option,"CHIP_RAM") == 0 ||
                    strcmp(option,"SLOW_RAM") == 0 ||
                    strcmp(option,"FAST_RAM") == 0 ||
                    strcmp(option,"MOBO_RAM") == 0 ||
                    strcmp(option,"Z3_RAM") == 0 ||
                    strcmp(option,"MOBO_MODEL") == 0 ||
                    strcmp(option,"CPU_REVISION") == 0 ||
                    strcmp(option,"CPU_COPROCESSOR") == 0;
 
  if(was_powered_on && must_be_off)
  {
      // If AROS is loaded, do not even power off when the selected configuration
      // would leave the machine with less than 1 MB total RAM. Otherwise the
      // emulator warning only appears delayed at a later power-on.
      auto rom_title = wrapper->emu->mem.getRomTraits().title;
      auto is_aros = [&](const char* t){ return t && strcmp(t, "AROS Kickstart replacement") == 0; };
      if (is_aros(rom_title)) {
          long chip = (strcmp(option,"CHIP_RAM") == 0) ? (long)util::parseNum(value) : (long)wrapper->emu->get(Opt::MEM_CHIP_RAM);
          long slow = (strcmp(option,"SLOW_RAM") == 0) ? (long)util::parseNum(value) : (long)wrapper->emu->get(Opt::MEM_SLOW_RAM);
          long fast = (strcmp(option,"FAST_RAM") == 0) ? (long)util::parseNum(value) : (long)wrapper->emu->get(Opt::MEM_FAST_RAM);
          long mobo = (strcmp(option,"MOBO_RAM") == 0) ? (long)util::parseNum(value) : (long)wrapper->emu->get(Opt::MEM_MOBO_RAM);
          long z3 = (strcmp(option,"Z3_RAM") == 0) ? (long)util::parseNum(value) : (long)wrapper->emu->get(Opt::MEM_Z3_RAM);
          if (chip + slow + fast + mobo + z3 < 1024) {
              sprintf(config_result, "The Aros Kickstart requires at least 1 MB of memory.");
              return config_result;
          }
      }
      wrapper->emu->powerOff();wrapper->emu->getEmulator().update();
  }

  try{
    if( strcmp(option,"AGNUS_REVISION") == 0)
    {
      wrapper->emu->set(Opt::AGNUS_REVISION, util::parseEnum <AgnusRevisionEnum>(value)); 
    }
    else if( strcmp(option,"DENISE_REVISION") == 0)
    {
      wrapper->emu->set(Opt::DENISE_REVISION, util::parseEnum <DeniseRevEnum>(value));
    }
    else if(strcmp(option,"MOBO_MODEL") == 0)
    {
      wrapper->emu->set(Opt::MOBO_MODEL, util::parseEnum<MotherboardModelEnum>(value));
    }
    else if( strcmp(option,"WARP_MODE") == 0)
    {
      wrapper->emu->set(Opt::AMIGA_WARP_MODE, util::parseEnum <WarpEnum>(
        value.size() > 5 && value.substr(0, 5) == "WARP_" ? 
        value.substr(5) //legacy: some websites still use the WARP_ prefix variant 
        : 
        value
      ));
    }
    else if( strcmp(option,"SER_DEVICE") == 0)
    {
      wrapper->emu->set(Opt(util::parseEnum <OptEnum>(std::string(option))), util::parseEnum<SerialPortDeviceEnum>(value));
    }
    else if(strcmp(option,"AUD.BUFFER_SIZE") == 0)
    {
      wrapper->emu->set(Opt::AUD_BUFFER_SIZE, util::parseNum(value));
    }
    else if(strcmp(option,"AUD.ASR") == 0)
    {
      wrapper->emu->set(Opt::AUD_ASR, util::parseBool(value));
    }
    else if ( strcmp(option,"BLITTER_ACCURACY") == 0 ||
              strcmp(option,"DRIVE_SPEED") == 0  ||
              strcmp(option,"CHIP_RAM") == 0  ||
              strcmp(option,"SLOW_RAM") == 0  ||
              strcmp(option,"FAST_RAM") == 0  ||
              strcmp(option,"MOBO_RAM") == 0  ||
              strcmp(option,"Z3_RAM") == 0  ||
              strcmp(option,"CPU_OVERCLOCKING") == 0 ||
              strcmp(option,"CPU_REVISION") == 0 ||
              strcmp(option,"CPU_COPROCESSOR") == 0
    )
    {
      if(strcmp(option,"BLITTER_ACCURACY") == 0)
      {//TODO kann nicht so bleiben
        wrapper->emu->set(Opt::BLITTER_ACCURACY, util::parseNum(value));
      }
      else if(strcmp(option,"DRIVE_SPEED") == 0)
      {//TODO kann nicht so bleiben
        wrapper->emu->set(Opt::DC_SPEED, util::parseNum(value));
      }
      else if(strcmp(option,"CPU_REVISION") == 0)
      {//TODO kann nicht so bleiben
        wrapper->emu->set(Opt::CPU_REVISION, util::parseNum(value));
      }
      else if(strcmp(option,"CPU_OVERCLOCKING") == 0)
      {//TODO kann nicht so bleiben
        wrapper->emu->set(Opt::CPU_OVERCLOCKING, util::parseNum(value));
      }
      else if(strcmp(option,"CPU_COPROCESSOR") == 0)
        wrapper->emu->set(Opt::CPU_COPROCESSOR, util::parseNum(value));
      else
        wrapper->emu->set(Opt(util::parseEnum <OptEnum>(std::string(option))), util::parseNum(value));
    }
    else if ( strcmp(option,"DMA_DEBUG_CHANNEL") == 0 )
    {
//todo
      wrapper->emu->set(Opt(util::parseEnum <OptEnum>(std::string(option))),  util::parseBool(value));
    }
    else if(strcmp(option,"DEBUG_ENABLE") == 0)
    {
      wrapper->emu->set(
        Opt::XRAY_MODE,
        (i64)(util::parseBool(value) ? XRayMode::DMA : XRayMode::NONE));
      wrapper->emu->set(Opt::XRAY_OVERLAY, util::parseBool(value));
    }
    else if(strcmp(option,"OPT_EMU_RUN_AHEAD") == 0)
    {
      auto frames=util::parseNum(value);
      printf("calling amiga->configure %s = %lld\n", option, frames);
      wrapper->emu->set(Opt::AMIGA_RUN_AHEAD, frames);
    }
    else if( strcmp(option,"OPT_AMIGA_SPEED_BOOST") == 0)
    {
      boost_param=(signed) util::parseNum(value);
      /* setting
        sync mode: { vsync x1/4=-4, ..., vsync=1, vsync x2=2, 50%=50, 75%=75, 100%, 150%, 200% }
      */
      if(boost_param <= 4)
      {
        vsync=true;
        calibrate_boost(boost_param);
      }
      else
      {
        vsync=false;
        wrapper->emu->set(Opt::AMIGA_SPEED_BOOST, boost_param);
        speed_boost= ((double) boost_param) / 100.0;
      }
      requested_targetFrameCount_reset=true; 
    }
    else
    {
      wrapper->emu->set(Opt(util::parseEnum <OptEnum>(std::string(option))), util::parseBool(value)); 
      wrapper->emu->getEmulator().update();
    }

    if(was_powered_on && must_be_off)
    {
        wrapper->emu->powerOn();
        if(was_running) wrapper->emu->run();
    }

    // execute the queued commands, otherwise a subsequent
    // wasm_get_config_item() would still report the previous values
    wrapper->emu->getEmulator().update();
  }
  catch(std::exception &exception) {
//    ErrorCode ec=exception.data;
//    sprintf(config_result,"%s", ErrorCodeEnum::key(ec));
    printf("unknown key wasm_configure %s = %s\n", option, value.c_str());

    sprintf(config_result,"%s", exception.what());
  }
  return config_result; 
}
extern "C" const char* wasm_configure_multi(char* _config)
{
  sprintf(config_result,"");
  auto config = std::string(_config);
  if(log_on) printf("wasm_configure_multi %s\n", config.c_str());

  bool was_powered_on = wrapper->emu->isPoweredOn();
  bool was_running = wrapper->emu->isRunning();

  struct Entry { std::string option; std::string value; };
  std::vector<Entry> entries;
  size_t start = 0;
  while (start < config.size())
  {
    size_t end = config.find('\n', start);
    if (end == std::string::npos) end = config.size();
    std::string line = config.substr(start, end - start);
    start = end + 1;
    if(line.empty()) continue;

    size_t eq = line.find('=');
    if(eq == std::string::npos)
    {
      printf("wasm_configure_multi malformed line: %s\n", line.c_str());
      continue;
    }
    std::string option = line.substr(0, eq);
    std::string value  = line.substr(eq + 1);
    entries.push_back({option, value});
  }

  // If AROS is loaded, verify the resulting total RAM before powering off.
  auto rom_title = wrapper->emu->mem.getRomTraits().title;
  auto is_aros = [&](const char* t){ return t && strcmp(t, "AROS Kickstart replacement") == 0; };
  if (is_aros(rom_title)) {
      auto entry = [&](const std::string& key) -> const std::string* {
          for (auto &e : entries) if (e.option == key) return &e.value;
          return nullptr;
      };
      auto memValue = [&](const std::string& key, long current) -> long {
          auto* v = entry(key);
          return v ? (long)util::parseNum(*v) : current;
      };
      long chip = memValue("CHIP_RAM", (long)wrapper->emu->get(Opt::MEM_CHIP_RAM));
      long slow = memValue("SLOW_RAM", (long)wrapper->emu->get(Opt::MEM_SLOW_RAM));
      long fast = memValue("FAST_RAM", (long)wrapper->emu->get(Opt::MEM_FAST_RAM));
      long mobo = memValue("MOBO_RAM", (long)wrapper->emu->get(Opt::MEM_MOBO_RAM));
      long z3 = memValue("Z3_RAM", (long)wrapper->emu->get(Opt::MEM_Z3_RAM));
      if (chip + slow + fast + mobo + z3 < 1024) {
          sprintf(config_result, "The Aros Kickstart requires at least 1 MB of memory.");
          return config_result;
      }
  }

  if(was_powered_on)
  {
      wrapper->emu->powerOff(); wrapper->emu->getEmulator().update();
  }

  try
  {
    for (auto &kv : entries)
    {
      const std::string &option = kv.option;
      const std::string &value  = kv.value;

      if(log_on) printf("wasm_configure_multi %s = %s\n", option.c_str(), value.c_str());

      if( strcmp(option.c_str(),"AGNUS_REVISION") == 0)
        wrapper->emu->set(Opt::AGNUS_REVISION, util::parseEnum <AgnusRevisionEnum>(value));
      else if( strcmp(option.c_str(),"DENISE_REVISION") == 0)
        wrapper->emu->set(Opt::DENISE_REVISION, util::parseEnum <DeniseRevEnum>(value));
      else if( strcmp(option.c_str(),"CIA_REVISION") == 0)
        wrapper->emu->set(Opt::CIA_REVISION, util::parseEnum <CIARevEnum>(value));
      else if( strcmp(option.c_str(),"CHIP_RAM") == 0  ||
               strcmp(option.c_str(),"SLOW_RAM") == 0  ||
               strcmp(option.c_str(),"FAST_RAM") == 0  ||
               strcmp(option.c_str(),"MOBO_RAM") == 0  ||
               strcmp(option.c_str(),"Z3_RAM") == 0)
        wrapper->emu->set(Opt(util::parseEnum <OptEnum>(option)), util::parseNum(value));
      else if( strcmp(option.c_str(),"CPU_REVISION") == 0)
        wrapper->emu->set(Opt::CPU_REVISION, util::parseNum(value));
      else if( strcmp(option.c_str(),"CPU_OVERCLOCKING") == 0)
        wrapper->emu->set(Opt::CPU_OVERCLOCKING, util::parseNum(value));
      else if( strcmp(option.c_str(),"CPU_COPROCESSOR") == 0)
        wrapper->emu->set(Opt::CPU_COPROCESSOR, util::parseNum(value));
      else if( strcmp(option.c_str(),"MOBO_MODEL") == 0)
        wrapper->emu->set(Opt::MOBO_MODEL, util::parseEnum<MotherboardModelEnum>(value));
      else
      {
        printf("wasm_configure_multi unknown key: %s\n", option.c_str());
        sprintf(config_result,"unknown key wasm_configure_multi %s", option.c_str());
        return config_result;
      }
    }

    if(was_powered_on)
    {
      wrapper->emu->powerOn();
      if(was_running) wrapper->emu->run();
    }

    // execute the queued commands, otherwise a subsequent
    // wasm_get_config_item() would still report the previous values
    wrapper->emu->getEmulator().update();
  }
  catch(std::exception &exception) {
    printf("wasm_configure_multi error: %s\n", exception.what());
    if(config_result[0] == '\0')
      sprintf(config_result,"%s", exception.what());
  }
  return config_result; 
}

extern "C" void wasm_print_error(unsigned exception_ptr)
{
  if(exception_ptr!=0)
  {
    string s= std::string(reinterpret_cast<std::exception *>(exception_ptr)->what());
    printf("uncaught exception %u: %s\n",exception_ptr, s.c_str());
  }
}


Buffer<float> leftChannel;
extern "C" u32 wasm_leftChannelBuffer()
{
    if (leftChannel.size == 0)
        leftChannel.init(2048, 0);
    return (u32)leftChannel.ptr;
}

Buffer<float> rightChannel;
extern "C" u32 wasm_rightChannelBuffer()
{
    if (rightChannel.size == 0)
        rightChannel.init(2048, 0);
    return (u32)rightChannel.ptr;
}
extern "C" void wasm_update_audio(int offset)
{
//    assert(offset == 0 || offset == leftChannel.size / 2);

  float *left = leftChannel.ptr + offset;
  float *right = rightChannel.ptr + offset;
  auto samples = leftChannel.size / 2;
  wrapper->emu->audioPort.copyStereo(left, right, samples);
  sum_samples += samples; 
}

extern "C" void wasm_write_string_to_ser(char* chars_to_send)
{
    wrapper->emu->getSerialPort() << std::string(chars_to_send);
}

/*extern "C" void wasm_write_bytes_to_ser(u8 *bytes_to_send, u32 length)
{
    if(wrapper->emu->agnus.id[SLOT_SER] != SER_RECEIVE)
    {
      wrapper->emu->remoteManager.serServer.didConnect();
    }
    auto &serserver = wrapper->emu->remoteManager.serServer;
    for (u32 i=0; i<length; i++) { 
      serserver.processIncomingByte((u8)bytes_to_send[i]); 
    }
}*/

extern "C" void wasm_write_byte_to_ser(u8 byte_to_send)
{
    wrapper->emu->getSerialPort() << static_cast<char>(byte_to_send);
}

extern "C" double wasm_activity(u8 id, u8 read_or_write)
{
    double value=0.0;
    auto dma = wrapper->emu->agnus.getMetrics();
    if(id==0)
      value= dma.copperActivity /(313 *120);
    else if(id==1)
      value= dma.blitterActivity /(313 *120);
    else if(id==2)
      value= dma.diskActivity /(313 *3);
    else if(id==3)
      value= dma.audioActivity /(313 *4);
    else if(id==4)
      value= dma.spriteActivity /(313 *16);
    else if(id==5)
      value= dma.bitplaneActivity /(39330);
    else if(id==6)
    {
      /* let mem = amiga.mem.getStats()
        let max = Float((HPOS_CNT_PAL * VPOS_CNT) / 2)
        let chipR = Float(mem.chipReads.accumulated) / max
        let chipW = Float(mem.chipWrites.accumulated) / max
        let slowR = Float(mem.slowReads.accumulated) / max
        let slowW = Float(mem.slowWrites.accumulated) / max
        let fastR = Float(mem.fastReads.accumulated) / max
        let fastW = Float(mem.fastWrites.accumulated) / max
        let kickR = Float(mem.kickReads.accumulated) / max
        let kickW = Float(mem.kickWrites.accumulated) / max
        
        addValues(Monitors.Monitor.chipRam, chipR, chipW)
        addValues(Monitors.Monitor.slowRam, slowR, slowW)
        addValues(Monitors.Monitor.fastRam, fastR, fastW)
        addValues(Monitors.Monitor.kickRom, kickR, kickW)*/
        auto mem = wrapper->emu->mem.getMetrics();
        auto max = float(PAL::HPOS_CNT * VPOS_CNT) / 2.0;
        value = float(
          read_or_write == 0 ? mem.chipReads.accumulated : mem.chipWrites.accumulated
          )  / max;
    }
    else if(id==7)
    {
        auto mem = wrapper->emu->mem.getMetrics();
        auto max = float(PAL::HPOS_CNT * VPOS_CNT) / 2.0;
        value= float(
          read_or_write == 0 ? mem.slowReads.accumulated : mem.slowWrites.accumulated
          )  / max;
    }
    else if(id==8)
    {
        auto mem = wrapper->emu->mem.getMetrics();
        auto max = float(PAL::HPOS_CNT * VPOS_CNT) / 2.0;
        value = float(
          read_or_write == 0 ? mem.fastReads.accumulated : mem.fastWrites.accumulated
          )  / max;
    }
    else if(id==9)
    {
        auto mem = wrapper->emu->mem.getMetrics();
        auto max = float(PAL::HPOS_CNT * VPOS_CNT) / 2.0;
        value = float(
          read_or_write == 0 ? mem.kickReads.accumulated : mem.kickWrites.accumulated
          )  / max;
    }

  //  printf("activity_id: %u, rw: %u =%lf\n",id, read_or_write,value);

    return value;
}


Thumbnail preview;
extern "C" char* wasm_save_workspace(char* path)
{

  preview.take(wrapper->emu->getAmiga());

  sprintf(wasm_pull_user_snapshot_file_json_result, "{\"address\":%lu, \"size\": %u, \"width\": %d, \"height\":%d }",
    (unsigned long)preview.screen, 
    preview.width*preview.height*4,
    preview.width,
    preview.height
    );

  try{
    auto xray_mode = wrapper->emu->get(Opt::XRAY_MODE);
    wrapper->emu->set(Opt::XRAY_MODE, (i64)XRayMode::NONE);
    wrapper->emu->getEmulator().update();

    wrapper->emu->amiga.saveWorkspace(path);

    wrapper->emu->set(Opt::XRAY_MODE, xray_mode);
    wrapper->emu->getEmulator().update();
  }
  catch (const std::exception& e) {
    printf("Error %s\n", e.what());
    EM_ASM(
    {
      alert(`Error - ${UTF8ToString($0)}`);
    }, e.what());    
  }

  return wasm_pull_user_snapshot_file_json_result;
}

extern "C" void wasm_load_workspace(char* path)
{
  printf("wasm_load_workspace build=%s path=%s\n",
         Amiga::build().c_str(), path);
  EM_ASM({
    console.info("wasm_load_workspace", UTF8ToString($0), UTF8ToString($1));
  }, Amiga::build().c_str(), path);
  try{
    auto xray_mode = wrapper->emu->get(Opt::XRAY_MODE);
    auto channel0 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL0);
    auto channel1 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL1);
    auto channel2 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL2);
    auto channel3 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL3);
    auto channel4 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL4);
    auto channel5 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL5);
    auto channel6 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL6);
    auto channel7 = wrapper->emu->get(Opt::XRAY_DMA_CHANNEL7);

    wrapper->emu->amiga.loadWorkspace(path);

    wrapper->emu->set(Opt::XRAY_MODE, xray_mode);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL0, channel0);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL1, channel1);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL2, channel2);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL3, channel3);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL4, channel4);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL5, channel5);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL6, channel6);
    wrapper->emu->set(Opt::XRAY_DMA_CHANNEL7, channel7);
    wrapper->emu->getEmulator().update();

  }
  catch (const std::exception& e) {
    printf("wasm_load_workspace caught error='%s'\n", e.what());
    EM_ASM(
    {
      console.error("wasm_load_workspace caught:", UTF8ToString($0));
      alert(`Error - ${UTF8ToString($0)}`);
    }, e.what());    
  }
}

extern "C" void wasm_retro_shell(char* cmd)
{
  if( strcmp(cmd,"unmute") == 0)
  {
    printf("do unmute\n");
    wrapper->emu->getAudioPort().unmute(10000);
  }
  else
    wrapper->emu->retroShell.execScriptAsync(std::string(cmd));
}

// Interactive RetroShell console bindings (modeled after vAmigaNet)
extern "C" const char* wasm_retro_shell_get_text()
{
  static std::string text;
  text = wrapper->emu->retroShell.text();
  return text.c_str();
}

extern "C" int wasm_retro_shell_get_cursor()
{
  return (int)wrapper->emu->retroShell.getInfo().cursorRel;
}

// Returns the active console: 0 = Commander, 1 = Debugger, 2 = Navigator
extern "C" int wasm_retro_shell_get_console()
{
  return (int)wrapper->emu->retroShell.getInfo().console;
}

extern "C" void wasm_retro_shell_press_key(int c)
{
  wrapper->emu->retroShell.press((char)c);
  // Process the command queue right away so RetroShell also reacts while the
  // emulator is paused (RSH_EXECUTE would otherwise only run in the run loop).
  wrapper->emu->getEmulator().update();
}

extern "C" void wasm_retro_shell_press_special(int key, int shift)
{
  wrapper->emu->retroShell.press((RSKey)key, shift != 0);
  wrapper->emu->getEmulator().update();
}
