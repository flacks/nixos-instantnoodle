#!/usr/bin/env python3
"""Exercise the actual Waydroid configure callback without Android/Wayland servers."""
import pathlib, subprocess, sys, tempfile, os
source=pathlib.Path(sys.argv[1]).read_text()
def function(signature):
 start=source.index(signature)
 start=source.rfind('\n',0,start)+1
 brace=source.index('{',start); depth=1; end=brace+1
 while depth:
  depth += (source[end]=='{')-(source[end]=='}'); end+=1
 return source[start:end]
preamble=r'''
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <cstdio>
#define PROPERTY_VALUE_MAX 92
std::unordered_map<std::string,std::string> properties;
int property_get(const char* key,char* value,const char*) {
 auto it=properties.find(key); if(it==properties.end()) return 0;
 strcpy(value,it->second.c_str()); return it->second.size();
}
struct display { int width=360,height=770,req_width=360,req_height=770;
 bool isMaximized=true,wm_base=true; };
struct window { struct display* display; void* xdg_surface=nullptr; };
struct xdg_toplevel {}; struct wl_array {};
int hotplugs=0,geometry=0;
void do_hotplug(struct display*) { ++hotplugs; }
void xdg_surface_set_window_geometry(void*,int,int,int,int) { ++geometry; }
void check(bool value,const char* message) {
 if(!value) { fprintf(stderr,"FAIL: %s\n",message); exit(1); }
}
'''
body=r'''
int main() {
 struct display d; struct window w{&d};
 xdg_toplevel_handle_configure(&w,nullptr,360,770,nullptr);
 check(hotplugs==0,"focus-only configure must preserve display and touch device");
 check(geometry==0,"unchanged size must preserve window geometry");
 xdg_toplevel_handle_configure(&w,nullptr,770,360,nullptr);
 check(hotplugs==1 && d.width==770 && d.height==360,"rotation must reconfigure once");
 xdg_toplevel_handle_configure(&w,nullptr,770,360,nullptr);
 check(hotplugs==1,"repeated rotated configure must be ignored");
 xdg_toplevel_handle_configure(&w,nullptr,0,0,nullptr);
 check(hotplugs==1 && d.width==770 && d.height==360,"unspecified size must preserve current size");
 properties["persist.waydroid.width"]="770";
 properties["persist.waydroid.height"]="360";
 xdg_toplevel_handle_configure(&w,nullptr,360,770,nullptr);
 check(hotplugs==1,"fixed-size override must not trigger false reconnect");
 check(d.req_width==360 && d.req_height==770,"requested size must remain available for calibration");
 puts("PASS: focus, rotation, repeated configure, unspecified size, and fixed-size override");
}
'''
code=preamble+function('void choose_width_height')+'\nstatic void\n'+function('xdg_toplevel_handle_configure')+'\n'+body
with tempfile.TemporaryDirectory() as tmp:
 p=pathlib.Path(tmp);(p/'test.cpp').write_text(code)
 subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror',str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
