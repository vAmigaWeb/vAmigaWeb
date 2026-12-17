const url_root_path= self.location.pathname.replace("/sw.js","");
const core_version  = '6.0.1'; //must match the version reported by the Core
const ui_version = '@ui_version@'+url_root_path.replace("/","_");
const needs_shared_array_buffer=@needs_shared_array_buffer@; //true when vAmiga runs in separat worker thread
const cache_name = `${core_version}@${ui_version}`;
const settings_cache = 'settings';

set_settings_cache_value = async function (key, value)
{
    let settings = await caches.open(settings_cache);
    await settings.put(key, new Response(value) );
}
get_settings_cache_value= async function (key)
{
    let settings = await caches.open(settings_cache);
    let response=await settings.match(key)
    if(response==undefined)
        return null;
    return await response.text();
}

async function get_active_cache_name()
{
    let v = await get_settings_cache_value('active_version');
    return v!=null ? v:cache_name;
}

//get messages from the web app
self.addEventListener("message", async evt => {
  const client = evt.source;
  if(evt.data == "version")
  {
    //set the active_cache_name to the cache_name of this sw in case of no active version set yet!
    await set_settings_cache_value("active_version", await get_active_cache_name());

    client.postMessage({core: core_version, ui: ui_version, cache_name: cache_name});
  }
});


// install event
self.addEventListener('install', evt => {
  console.log('service worker installed');
  self.skipWaiting();
});

// activate event
self.addEventListener('activate', evt => {
  console.log('service worker activated');
  let check_and_update=async () =>{    
    current_version=await get_settings_cache_value("active_version");
    if(current_version == null)
    {      
      console.log("current version of vAmigaWeb does not yet support update dialog, enforce install...");
      let keys = await caches.keys();
      for(c of keys)
      {
        if(c != settings_cache)
        {
          console.log('deleting cache files:'+c);
          await caches.delete(c);
        }
      }
      // and set active version
      await set_settings_cache_value("active_version", cache_name);
      // and reload app
      const tabs = await self.clients.matchAll({type:'window'});
      tabs.forEach((tab)=>{ tab.navigate(tab.url) });
    }
    else if(current_version != cache_name)
    {
      // active version older than 4.3.6 does not support AGA
      let core_v = current_version.split('@')[0];
      if (core_v < "4.3.6") {
        //when older than 436 non aga release, force potential crashed stuck install to use the new version
        //which now has implemented some validation checks, to disable AGA which is not supported by these old versions,before switching back
        await set_settings_cache_value("active_version", cache_name);
      }
    }
  }
  evt.waitUntil( check_and_update());

/*    evt.waitUntil(
      caches.keys().then(keys => {
        console.log('deleting cache files:'+keys);
        return Promise.all(keys.map(key => caches.delete(key)));
      })
    );
*/
});

self.addEventListener('fetch', function(event){
  event.respondWith(async function () {

      try {
        let caches_keys = await caches.keys();
        
        let installed_versions = caches_keys.filter(c => c.includes('@'));
        
        if(url_root_path.includes("uat"))
          installed_versions = installed_versions.filter(c => c.includes('uat'));
        else
          installed_versions = installed_versions.filter(c => !c.includes('uat'));

        console.log("installed_versions:");
        console.log(installed_versions);

        //is already a version without the safari26 bug ? No? Force upgrade
        let force_upgrade = installed_versions.every(c=> c < "4.3.1@2025_10_01");

        console.log("force upgrade="+force_upgrade);

        if(force_upgrade)
          await set_settings_cache_value("active_version", cache_name);
      } catch (err) {
          console.error("Error checking cache version:", err);
      }

      //is this url one that should not be cached at all ? 
      if(
        event.request.url.toLowerCase().startsWith('https://vamigaweb.github.io/doc')
        ||
        !(event.request.url.toLowerCase().startsWith('https://vamigaweb.github.io')
          || event.request.url.toLowerCase().startsWith('https://mithrendal.github.io')
         )
        ||
        event.request.url.toLowerCase().endsWith('vamigaweb_player.js')
        ||
        event.request.url.endsWith('run.html')
	      ||
        event.request.url.endsWith('cache_me=false')
        ||
        event.request.url.startsWith('https://cloud.umami.is')
      )
      {
        console.log('sw: do not cache fetched resource: '+event.request.url);
        return fetch(event.request);
      }
      else
      {
        //try to get it from the cache
        let active_cache_name = await get_active_cache_name();
        var cache = await caches.open(active_cache_name);
        var cachedResponsePromise = await cache.match(event.request);
        if(cachedResponsePromise)
        {
          console.log('sw: get from '+active_cache_name+' cached resource: '+event.request.url);
          
          const newHeaders = new Headers(cachedResponsePromise.headers);
          //prevent the browser memory cache from bypassing the sw (would mix versions)
          newHeaders.set("Cache-Control", "no-cache");
          if(needs_shared_array_buffer)
          {
            newHeaders.set("Cross-Origin-Embedder-Policy", "require-corp");
            newHeaders.set("Cross-Origin-Opener-Policy", "same-origin");
          }
          const moddedResponse = new Response(cachedResponsePromise.body, {
            status: cachedResponsePromise.status,
            statusText: cachedResponsePromise.statusText,
            headers: newHeaders,
          });
  
          return moddedResponse;
//          return cachedResponsePromise;
        }

        //if not in cache try to fetch
      	//with no-cache because we dont want to cache a 304 response ...
	      //learn more here
	      //https://stackoverflow.com/questions/29246444/fetch-how-do-you-make-a-non-cached-request 
        
        //to cache vAmiga.html instead of the sw installer index.html 
        let sw_request=event.request;
/*        if(event.request.url.endsWith(url_root_path+'/'))
        {
          sw_request = `${event.request.url}vAmiga.html`;
        }
*/
        var networkResponse = await fetch(sw_request, {cache: "no-cache"});
        event.waitUntil(
          async function () 
          {
            try {
              if(active_cache_name != cache_name)
              {
                //never mix latest files into an older installed version
                console.log(`sw: ${active_cache_name} is not the latest version, not caching resource: ${event.request.url}`);
              }
              else if(networkResponse.status == 200)
              {
                console.log(`sw: status=200 into ${active_cache_name} putting fetched resource: ${event.request.url}`);
                await cache.put(event.request, networkResponse.clone());
              }
              else
              {
                console.error(`sw: ${active_cache_name} received code ${networkResponse.code} for resource: ${event.request.url}`);
              }
            }
            catch(e) { console.error(`exception during fetch ${e}`); }
          }()
        );   


        const newHeaders = new Headers(networkResponse.headers);
        newHeaders.set("Cache-Control", "no-cache");
        if(needs_shared_array_buffer)
        {
          newHeaders.set("Cross-Origin-Embedder-Policy", "require-corp");
          newHeaders.set("Cross-Origin-Opener-Policy", "same-origin");
        }
        const moddedResponse = new Response(networkResponse.body, {
          status: networkResponse.status,
          statusText: networkResponse.statusText,
          headers: newHeaders,
        });
        return moddedResponse;
      }
   }());
});
