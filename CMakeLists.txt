cmake_minimum_required(VERSION 3.16)

project(vAmiga C CXX)
set(CMAKE_BUILD_TYPE Release)

#add_compile_options(-g)

#to build a worker built 
#1.set thread_type to "worker"
#2.go to the sw.js and set needs_shared_array_buffer=true
set(thread_type "nonworker")
#set(thread_type "worker")

# Specify the C++ standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)
set(CMAKE_CXX_EXTENSIONS False)

add_executable(vAmiga main.cpp OtherFile.cpp)
#target_link_options(vAmiga PRIVATE -g)

if("${thread_type}" STREQUAL "worker")
	target_compile_options(vAmiga PRIVATE -sWASM_WORKERS)
	add_definitions(-Dwasm_worker)
else()
endif()

target_compile_options(vAmiga PRIVATE 
	-Wall -Werror -Wno-braced-scalar-init
	-Wno-unused-parameter
	-O3 -mnontrapping-fptoint -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0 -flto
	-Wfatal-errors	
	-sUSE_ZLIB=1
)

add_subdirectory("Core" "VACore")
target_link_libraries(vAmiga VACore)

#configure the service worker
file(READ sw_template.js sw_template)
string(TIMESTAMP ui_version "%Y_%m_%d_%H_%M")
if("${thread_type}" STREQUAL "worker")
	set(needs_shared_array_buffer "true")
	file(CONFIGURE OUTPUT sw.js CONTENT "${sw_template}" @ONLY)

	#bug iOS/iPadOS does not allow mem growing on a shared_array_buffer therefore we set it to a fixed size 
	target_link_options(vAmiga PRIVATE
		-sWASM_WORKERS
		--shell-file=../shell.html
		-O3
		-mnontrapping-fptoint
		-fwasm-exceptions
		-sWASM_LEGACY_EXCEPTIONS=0
		-flto
		-sINITIAL_MEMORY=1024MB
		-sTOTAL_STACK=32MB
		-sALLOW_MEMORY_GROWTH=0
		-sEXPORTED_RUNTIME_METHODS=cwrap,ccall,HEAPU8,HEAPU16,HEAPF32
		-sEXPORTED_FUNCTIONS=_wasm_delete_disk,_malloc,_free,_main,_wasm_loadFile,_wasm_mem_patch,_wasm_key,_wasm_joystick,_wasm_reset,_wasm_halt,_wasm_run,_wasm_take_user_snapshot,_wasm_set_warp,_wasm_set_manual_warp,_wasm_delete_user_snapshot,_wasm_sprite_info,_wasm_cut_layers,_wasm_rom_info,_wasm_rom_classify,_wasm_get_cpu_cycles,_wasm_set_color_palette,_wasm_schedule_key,_wasm_peek,_wasm_peek16,_wasm_set_bitplane_guess,_wasm_get_bitplane_areas,_wasm_set_write_tracking,_wasm_get_write_owner,_wasm_get_write_owner_ptr,_wasm_get_write_frame_ptr,_wasm_get_read_frame_ptr,_wasm_get_access_frame,_wasm_get_access_chip_size,_wasm_get_access_slow_size,_wasm_get_access_fast_size,_wasm_get_fast_base,_wasm_get_access_mobo_size,_wasm_get_access_z3_size,_wasm_get_mobo_base,_wasm_get_z3_base,_wasm_get_port_width,_wasm_get_rom_size,_wasm_poke,_wasm_export_disk,_wasm_export_as_folder,_wasm_has_disk,_wasm_configure,_wasm_configure_multi,_wasm_write_string_to_ser,_wasm_write_byte_to_ser,_wasm_print_error,_wasm_power_on,_wasm_get_sound_buffer_address,_wasm_copy_into_sound_buffer,_wasm_set_sample_rate,_wasm_mouse,_wasm_mouse_button,_wasm_set_display,_wasm_auto_type,_wasm_set_target_fps,_wasm_get_renderer,_wasm_get_render_width,_wasm_get_render_height,_wasm_get_config_item,_wasm_get_core_version,_wasm_eject_disk,_wasm_draw_one_frame,_wasm_execute,_wasm_execute_one_frame,_wasm_pixel_buffer,_wasm_frame_info,_wasm_worker_run,_wasm_is_worker_built,_wasm_update_audio,_wasm_rightChannelBuffer,_wasm_leftChannelBuffer,_wasm_activity,_wasm_configure_key,_wasm_is_warping,_wasm_save_workspace,_wasm_load_workspace,_wasm_retro_shell,_wasm_retro_shell_get_text,_wasm_retro_shell_get_cursor,_wasm_retro_shell_get_console,_wasm_retro_shell_press_key,_wasm_retro_shell_press_special
		-sMAXIMUM_MEMORY=4GB
		-sDISABLE_DEPRECATED_FIND_EVENT_TARGET_BEHAVIOR=1
		-sLLD_REPORT_UNDEFINED
		-sASSERTIONS=0
		-sGL_ASSERTIONS=0
		-sNO_EXIT_RUNTIME=1
		-sWARN_UNALIGNED=1
		-mbulk-memory
		-sBINARYEN_EXTRA_PASSES=--one-caller-inline-max-function-size=500
	)
else()
	set(needs_shared_array_buffer "false")
	file(CONFIGURE OUTPUT sw.js CONTENT "${sw_template}" @ONLY)

	#bug iOS/iPadOS does not allow mem growing above 1GB consider using fixed memsize for >1GB 
	target_link_options(vAmiga PRIVATE
		--shell-file=../shell.html
		#optimisation
		-O3
		-mnontrapping-fptoint
		-fwasm-exceptions
		-sWASM_LEGACY_EXCEPTIONS=0
		-flto
		-mbulk-memory
		-sASSERTIONS=0
		-sGL_ASSERTIONS=0
		#filesystem support
		-lidbfs.js
		-sUSE_ZLIB=1
		#host memory settings
		-sINITIAL_MEMORY=320MB
		-sTOTAL_STACK=32MB
		-sALLOW_MEMORY_GROWTH=1
		-sMAXIMUM_MEMORY=4GB
		#exported functions and runtime methods
		-sEXPORTED_RUNTIME_METHODS=cwrap,ccall,HEAPU8,HEAPU16,HEAPF32,IDBFS
		-sEXPORTED_FUNCTIONS=_wasm_delete_disk,_malloc,_free,_main,_wasm_loadFile,_wasm_mem_patch,_wasm_key,_wasm_joystick,_wasm_reset,_wasm_halt,_wasm_run,_wasm_take_user_snapshot,_wasm_set_warp,_wasm_set_manual_warp,_wasm_delete_user_snapshot,_wasm_sprite_info,_wasm_cut_layers,_wasm_rom_info,_wasm_rom_classify,_wasm_get_cpu_cycles,_wasm_set_color_palette,_wasm_schedule_key,_wasm_peek,_wasm_peek16,_wasm_set_bitplane_guess,_wasm_get_bitplane_areas,_wasm_set_write_tracking,_wasm_get_write_owner,_wasm_get_write_owner_ptr,_wasm_get_write_frame_ptr,_wasm_get_read_frame_ptr,_wasm_get_access_frame,_wasm_get_access_chip_size,_wasm_get_access_slow_size,_wasm_get_access_fast_size,_wasm_get_fast_base,_wasm_get_access_mobo_size,_wasm_get_access_z3_size,_wasm_get_mobo_base,_wasm_get_z3_base,_wasm_get_port_width,_wasm_get_rom_size,_wasm_poke,_wasm_export_disk,_wasm_export_as_folder,_wasm_has_disk,_wasm_configure,_wasm_configure_multi,_wasm_write_string_to_ser,_wasm_write_byte_to_ser,_wasm_print_error,_wasm_power_on,_wasm_get_sound_buffer_address,_wasm_copy_into_sound_buffer,_wasm_set_sample_rate,_wasm_mouse,_wasm_mouse_button,_wasm_set_display,_wasm_auto_type,_wasm_set_target_fps,_wasm_get_renderer,_wasm_get_render_width,_wasm_get_render_height,_wasm_get_config_item,_wasm_get_core_version,_wasm_eject_disk,_wasm_draw_one_frame,_wasm_execute,_wasm_execute_one_frame,_wasm_pixel_buffer,_wasm_frame_info,_wasm_worker_run,_wasm_is_worker_built,_wasm_update_audio,_wasm_rightChannelBuffer,_wasm_leftChannelBuffer,_wasm_activity,_wasm_configure_key,_wasm_is_warping,_wasm_save_workspace,_wasm_load_workspace,_wasm_retro_shell,_wasm_retro_shell_get_text,_wasm_retro_shell_get_cursor,_wasm_retro_shell_get_console,_wasm_retro_shell_press_key,_wasm_retro_shell_press_special
		-sDISABLE_DEPRECATED_FIND_EVENT_TARGET_BEHAVIOR=1
		-sLLD_REPORT_UNDEFINED
		-sNO_EXIT_RUNTIME=1
#		-sWARN_UNALIGNED=1
		#only safari shows 20% performance regression since vamiga v2.4. To fix it safari
		#needs the following sBINARYEN_EXTRA_PASSES flag 
		-sBINARYEN_EXTRA_PASSES=--one-caller-inline-max-function-size=500
	)
endif()

set(CMAKE_EXECUTABLE_SUFFIX ".html")

#run local webserver
if("${thread_type}" STREQUAL "worker")
	#run worker version on local webserver
	add_custom_target(run
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.html ../index.html
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.js ..
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.ww.js ..
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.wasm ..
		COMMAND ${CMAKE_COMMAND} -E copy sw.js ..
	#    COMMAND ${CMAKE_COMMAND} -E chdir .. python3 -m http.server 8080
			COMMAND ${CMAKE_COMMAND} -E chdir .. python3 ./https.py
			DEPENDS vAmiga
	)
else()
	add_custom_target(run
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.html ../index.html
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.js ..
		COMMAND ${CMAKE_COMMAND} -E copy vAmiga.wasm ..
		COMMAND ${CMAKE_COMMAND} -E copy sw.js ..
		COMMAND ${CMAKE_COMMAND} -E chdir .. python3 -m http.server 8080
		DEPENDS vAmiga
	)
endif()







#publish complete build to a gh-pages folder
set(PUBLISH_FOLDER "../../vAmigaWeb.github.io")
add_custom_target(publish
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${PUBLISH_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${PUBLISH_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${PUBLISH_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${PUBLISH_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${PUBLISH_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/vAmiga.*
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/*.js
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/*.json
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/index.html
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/run.html
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${PUBLISH_FOLDER}/runcbm.html
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.html ${PUBLISH_FOLDER}/index.html
    COMMAND ${CMAKE_COMMAND} -E copy vAmiga.js ${PUBLISH_FOLDER}
    #the following line is only needed for the worker build
	#COMMAND ${CMAKE_COMMAND} -E copy vAmiga.ww.js ${PUBLISH_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.wasm ${PUBLISH_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../js ${PUBLISH_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../css ${PUBLISH_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../img ${PUBLISH_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../roms ${PUBLISH_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../sounds ${PUBLISH_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E copy ../run.html ${PUBLISH_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy ../runcbm.html ${PUBLISH_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy sw.js ${PUBLISH_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy ../manifest.json ${PUBLISH_FOLDER}
	DEPENDS vAmiga
)

set(UAT_FOLDER "../../uat")
add_custom_target(uat
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${UAT_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${UAT_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${UAT_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${UAT_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${UAT_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${UAT_FOLDER}/vAmiga.*
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${UAT_FOLDER}/*.js
#	COMMAND ${CMAKE_COMMAND} -E rm -f  ${UAT_FOLDER}/*.json
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${UAT_FOLDER}/index.html
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${UAT_FOLDER}/run.html
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.html ${UAT_FOLDER}/index.html
    COMMAND ${CMAKE_COMMAND} -E copy vAmiga.js ${UAT_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.wasm ${UAT_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../js ${UAT_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../css ${UAT_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../img ${UAT_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../roms ${UAT_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../sounds ${UAT_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E copy ../run.html ${UAT_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy sw.js ${UAT_FOLDER}
#	COMMAND ${CMAKE_COMMAND} -E copy ../manifest.json ${UAT_FOLDER}
	DEPENDS vAmiga
)

set(WORKER_FOLDER "../../worker")
add_custom_target(worker
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${WORKER_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${WORKER_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${WORKER_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${WORKER_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${WORKER_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/vAmiga.*
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/*.js
#	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/*.json
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/index.html
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/vAmiga.html
	COMMAND ${CMAKE_COMMAND} -E rm -f  ${WORKER_FOLDER}/run.html
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.html ${WORKER_FOLDER}/index.html
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.js ${WORKER_FOLDER}
    COMMAND ${CMAKE_COMMAND} -E copy vAmiga.ww.js ${WORKER_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy vAmiga.wasm ${WORKER_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../js ${WORKER_FOLDER}/js
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../css ${WORKER_FOLDER}/css
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../img ${WORKER_FOLDER}/img
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../roms ${WORKER_FOLDER}/roms
	COMMAND ${CMAKE_COMMAND} -E copy_directory ../sounds ${WORKER_FOLDER}/sounds
	COMMAND ${CMAKE_COMMAND} -E copy ../run.html ${WORKER_FOLDER}
	COMMAND ${CMAKE_COMMAND} -E copy sw.js ${WORKER_FOLDER}
	#COMMAND ${CMAKE_COMMAND} -E copy ../manifest.json ${WORKER_FOLDER}
	DEPENDS vAmiga
)