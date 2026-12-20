/* Build with cc -Wall -Wextra -Werror test_jobs.c -ljansson -o test_jobs.
 * Run in an empty temporary directory. No APK, SD or service operation is used. */
#define _GNU_SOURCE
#include <assert.h>
#include <sys/wait.h>
#include "../src/packages.h"
#undef RUN
#undef STATE
#undef NAND
#undef BUILTINS
#define RUN "run"
#define STATE "state"
#define NAND "nand"
#define BUILTINS "rom.json"
#define JOB "12345678123456781234567812345678"
#define DIRNAME QUEUE "/" JOB
#define STATUS DIRNAME "/status.json"
#define IMAGE DIRNAME "/image.eppk"

static int faults, attempts;
static pid_t injected_fork(void)
{
    attempts++;
    if (faults) { faults--; errno=EAGAIN; return -1; }
    return fork();
}

#define sync() ((void)0)
#include "../src/common.c"
#define fork injected_fork
#include "../src/install.c"
#undef fork
#define main manager_main
#include "../src/main.c"
#undef main

/* No ROM metadata, so change() stops before any command can run. */
bool valid_rom(json_t *rom) { assert(!rom); return false; }
int refresh(void) { abort(); }
int refresh_candidate(const char *pending) { (void)pending; abort(); }
bool newer(const char *v,const char *old) { (void)v; (void)old; abort(); }
bool selected_override(json_t *row,json_t *builtin) { (void)row; (void)builtin; abort(); }
int set_override(json_t *row,json_t *builtin,bool enabled)
{ (void)row; (void)builtin; (void)enabled; abort(); }
int package_record(json_t *r,const char *a,const char *b,const char *c,json_t *d,json_t *f)
{ (void)r; (void)a; (void)b; (void)c; (void)d; (void)f; abort(); }
json_t *installed(const char *root,json_t *rom) { (void)root; (void)rom; abort(); }

static void check(const char *action, int expected, bool pending, int error)
{
    json_auto_t *req=json_pack("{s:s,s:s,s:s}","job",JOB,"storage","nand","action",action);
    json_auto_t *resp=json_object();
    assert(manage(req,resp)==expected);
    assert(yes(resp,"pending")==pending);
    assert(json_integer_value(json_object_get(resp,"error"))==error);
}

static void join_worker(void)
{
    int status;
    assert(wait(&status)>0 && WIFEXITED(status) && WEXITSTATUS(status)==0);
}

int main(void)
{
    char tmp[]="/tmp/epass-jobs-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdirs(RUN));
    check("prepare",0,false,0);
    assert(!close(open(IMAGE,O_CREAT|O_WRONLY,0600)));
    faults=1;
    check("install",EAGAIN,false,EAGAIN);
    check("poll",0,false,EAGAIN);
    check("remove",EEXIST,false,0);
    assert(attempts==1 && !access(IMAGE,F_OK));
    assert(!mkdir(RUN "/lock",0700));
    check("install",0,true,0);
    join_worker();
    check("poll",0,false,EBUSY);
    assert(attempts==2 && !access(IMAGE,F_OK));
    assert(!rmdir(RUN "/lock"));
    int hold=open(RUN "/lock",O_CREAT|O_RDWR,0600);
    assert(hold>=0 && !flock(hold,LOCK_EX));
    check("install",0,true,0);
    check("poll",0,true,0);
    check("install",0,true,0);
    assert(!flock(hold,LOCK_UN));
    close(hold);
    join_worker();
    check("poll",0,false,EBADMSG);
    check("install",0,false,EBADMSG);
    assert(attempts==3 && access(IMAGE,F_OK));
    json_auto_t *orphan=json_pack("{s:s,s:b}","job",JOB,"pending",1);
    assert(!atomic_json(STATUS,orphan,true));
    check("poll",0,false,EINTR);
    for (int boot=0;boot<2;boot++) {
        FILE *f=fopen(STATUS,"w");
        assert(f && fputs("{",f)>=0 && !fclose(f));
        if (boot) interrupted();
        check("poll",0,false,EBADMSG);
        json_auto_t *saved=read_json(STATUS);
        assert(saved && !yes(saved,"pending"));
    }
    puts("fork failure, same-job retry, lock failure, live duplicate, orphan and corruption passed");
    assert(!unlink(STATUS) && !unlink(DIRNAME "/request.json") && !rmdir(DIRNAME));
    assert(!rmdir(QUEUE) && !rmdir(STATE) && !rmdir(NAND));
    assert(!unlink(RUN "/lock") && !unlink(RUN "/jobs.log") && !rmdir(RUN));
    assert(!chdir("/") && !rmdir(tmp));
    return 0;
}
