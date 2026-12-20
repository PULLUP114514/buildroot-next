"""Exercise the pinned player sources after applying Buildroot patches."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def function(source, name):
    start = source.index(name)
    return source[start:source.index('\n}', start)+2] + '\n'


apps = Path(sys.argv[1]) / 'applications'
drm = Path(sys.argv[2]) / 'src'
backend = (drm / 'ui_screens/platform/ui_backend_device.c').read_text()
driver = (drm / 'driver/drm_warpper.c').read_text()
misc = (drm / 'utils/misc.c').read_text()
mp = (apps / 'video_player/src/player/mediaplayer.c').read_text()
main = (drm / 'main.c').read_text()
code = r"""
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <stdatomic.h>
#include <unistd.h>
#include "gallery.h"
#define DISPLAYIMG_MAX_PATH_LENGTH 128
#define DISPLAYIMG_PATH "display"
#define LV_KEY_LEFT 1
#define LV_KEY_RIGHT 2
#define log_error(...)
#define log_info(...)
#define join_path(dst,sz,base,rel) snprintf(dst,sz,"%s/%s",base,rel)
""" + function(misc, 'bool path_is_file(') + function(misc, 'void set_lvgl_path(') + \
    backend[backend.index('typedef struct {\n    char *img_path;'):backend.index('// 供 ui_services_device')] + r"""
static void test_images(int total) {
    char name[512];
    assert(!mkdir("display",0700));
    for(int count=1;count<=257;count++) {
        snprintf(name,sizeof name,"display/D%03d.jpg",count);
        assert(!fclose(fopen(name,"w")));
        if (count<127 || (count>129 && count<257)) continue;
        dispimg_scan();
        bool found[258]={0};
        assert(s_di.count==count);
        for (int i=0;i<count;i++) {
            const char *path=ui_backend_dispimg_path();
            int index=0;
            assert(sscanf(strrchr(path,'/'),"/D%d.jpg",&index)==1);
            assert(index>0 && index<=count && !found[index]);
            found[index]=true;
            ui_backend_displayimg_key(LV_KEY_RIGHT);
        }
        printf("display pages %s verified\n",ui_backend_dispimg_size());
    }
    assert(!unlink("display/D001.jpg"));
    dispimg_scan();
    assert(s_di.count==256);
    dispimg_free(s_di.files,s_di.count);
    char prefix[200];
    memset(prefix,'a',sizeof(prefix)-1);
    prefix[sizeof(prefix)-1]=0;
    assert(!mkdir(prefix,0700) && !chdir(prefix));
    prefix[0]='b';
    assert(!mkdir(prefix,0700) && !chdir(prefix));
    for(int i=0;i<total;i++) {
        snprintf(name,sizeof name,"IMG%05d.jpg",i);
        assert(!fclose(fopen(name,"w")));
    }
    iv_gallery_t gallery;
    assert(iv_gallery_load(&gallery,"IMG00001.jpg"));
    assert(gallery.files.count==(size_t)total && gallery.files.current==1);
    size_t used=sizeof(gallery);
    assert(iv_gallery_prev(&gallery));
    for (int i=0;i<total;i++) {
        used+=sizeof(char *)+strlen(gallery.files.paths[i])+1;
        snprintf(name,sizeof name,"IMG%05d.jpg",i);
        assert(!strcmp(gallery.files.paths[i],name));
        assert(access(iv_gallery_current(&gallery),F_OK)==0);
        assert(iv_gallery_next(&gallery)==(i+1<total));
        assert(!unlink(name));
    }
    assert(used<512*1024);
    printf("gallery count=%d names and path buffers=%zu bytes\n",total,used);
    iv_gallery_free(&gallery);
}
typedef struct {int stream,playback,sample_idx,pending_flush,wrap_pending,seek_base_ms;} mp_dev_priv_t;
typedef struct {mp_dev_priv_t*priv;atomic_uint running,pos_ms,duration_ms,seek_target_ms,seek_pending,step_one,paused,exhausted;} mediaplayer_t;
#define mp_drain_smooth_q(m)
#define mp_wait_offscreen(m)
#define srgnvdec_playback_reset(...)
#define srgnvdec_stream_sample_ms(stream,i) (i)
#define mp_pacer_hold_end(mp)
static int overlap;
static int srgnvdec_stream_reset(int stream){return overlap==2?-1:0;}
static int mp_seek_sample(mp_dev_priv_t*p,unsigned target){return target;}
""" + function(mp,'int mediaplayer_seek_ms(') + r"""
static void mp_pacer_hold_begin(mediaplayer_t*m){
    if(overlap)assert(!mediaplayer_seek_ms(m,9000));
}
""" + function(mp,'static void mp_do_seek(') + r"""
static void test_seek(void) {
    for(int i=0;i<3;i++) {
        mp_dev_priv_t p={0};
        mediaplayer_t m={.priv=&p,.running=1,.duration_ms=10000,.exhausted=true};
        assert(!mediaplayer_seek_ms(&m,1000));
        overlap=i;
        mp_do_seek(&m);
        if(!i)assert(!mediaplayer_seek_ms(&m,9000));
        assert(m.seek_pending);
        overlap=0;
        mp_do_seek(&m);
        assert(m.pos_ms==9000 && !m.seek_pending && !m.exhausted);
    }
    puts("overlapping seeks with and without a failed reset passed");
}
static void test_present(void) {
    for (int mask=0;mask<32;++mask) {
        struct { atomic_bool thread_running,frame_presented; } g_drm_warpper={.thread_running=true},*drm_warpper=&g_drm_warpper;
        struct { atomic_bool running,frame_ready; } g_lvgl_drm_warp={.running=!!(mask&1),.frame_ready=!!(mask&2)};
        bool visible_ui=!!(mask&4),video_frame=!!(mask&8);
        int ret=(mask&16) ? -1:0;
""" + driver[driver.index('            if (!ret && (video_frame'):driver.index('            pthread_mutex_unlock(&drm_warpper->commit_mutex);', driver.index('            if (!ret && (video_frame'))] + r"""
        bool ready = """ + main[main.index('atomic_load(&g_drm_warpper.frame_presented)'):main.index(') > 0)',main.index('atomic_load(&g_drm_warpper.frame_presented)'))] + r""";
        assert(ready==((mask&3)==3 && (mask&12) && !(mask&16)));
    }
    puts("accepted/rejected first commits and running state passed");
}
int main(int argc, char **argv) {
    test_present();
    test_seek();
    test_images(argc>1 ? 256 : 8192);
    return 0;
}
"""

serial = (apps / 'terminal/serial-session.sh').read_text()
script = r'''
power=.
mode=mode
role_state=role
child=
owned_modules=
boost=1
detached=1
host=1
attempts=0
sleep() { attempts=$((attempts+1)); [ "$attempts" -lt 70 ] || exit 2; }
logger() { :; }
grep() { [ "$fault" != role ]; }
usbaioctl() {
    if [ "$1" = status ]; then echo "state=$state func=$func suspended=0"
    else calls="$calls,$*"; fi
}
fail() { exit 3; }
''' + serial[serial.index('wait_role()'):serial.index("trap 'exit 0'")] + r'''
state=$1
func=$2
fault=$3
calls=
''' + serial[serial.index('reply=$(usbaioctl status)'):serial.index('echo host >')] + r'''
if [ "$fault" = power ]; then power=./missing; fi
rc=0
restore || rc=$?
case "$fault:$state" in
    none:READY) [ "$calls" = ",none,select mtp" ] && [ "$rc" = 0 ] || exit 4 ;;
    none:RETRYING|none:GREETER) [ "$calls" = ",none,resume" ] && [ "$rc" = 0 ] || exit 5 ;;
    *) [ "$rc" = 1 ] && [ "$calls" = ",none" ] || exit 6 ;;
esac
echo "serial $state/$fault $calls polls=$attempts"
'''

with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    output = Path(os.environ.get('TEST_BIN', tmp / 'player')).resolve()
    (tmp / 'player.c').write_text(code)
    gallery = apps / 'image_viewer/src/viewer'
    files = apps / 'common/media_files'
    subprocess.run([*shlex.split(os.environ.get('CC', 'cc')), '-O2', '-I', files, '-I', gallery,
                    tmp / 'player.c', gallery / 'gallery.c', files / 'media_files.c', '-o', output], check=True)
    serial_path = output.with_suffix('.sh')
    serial_path.write_text(script)
    if 'TEST_BIN' not in os.environ:
        subprocess.run([output], cwd=tmp, timeout=40, check=True)
        for case in ('READY mtp none', 'GREETER greeter none', 'RETRYING - none',
                     'READY mtp role', 'READY mtp power'):
            subprocess.run(['busybox','sh',serial_path,*case.split()], cwd=tmp, timeout=3, check=True)
