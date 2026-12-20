#define _GNU_SOURCE
#include "packages.h"
#include <dirent.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <time.h>

/* Only receipts live on NAND for an SD job. Never derive a writable path
 * from a caller-supplied stage, and never create it after prepare. */
#define HISTORY 64
#define MAX_OPEN 64
#define UPLOAD_TTL (24*60*60)

bool job_id(const char *s)
{
    return strlen(s)==32 && strspn(s,"0123456789abcdef")==32;
}

bool boot_id(char boot[38])
{
    FILE *f=fopen("/proc/sys/kernel/random/boot_id","r");
    bool ok=f && fgets(boot,38,f) && strlen(boot)==37;
    if (f) fclose(f);
    return ok;
}

int free_space(const char *root, uint64_t bytes, bool sd)
{
    struct statvfs fs;
    if (statvfs(root,&fs)) return errno;
    if (!fs.f_frsize) return EIO;
    uint64_t available=(uint64_t)fs.f_bavail*fs.f_frsize;
    uint64_t reserve=sd ? 5*1024*1024 : 256*1024;
    return available<reserve || bytes>available-reserve ? ENOSPC : 0;
}

static bool on_card(json_t *req, json_int_t mount, const char *boot)
{
    return mount>0 && mount==json_integer_value(json_object_get(req,"mount")) &&
           !strcmp(str(req,"boot"),boot);
}

static bool owned_stage(const char *dir, const char *job)
{
    char path[PATHBUF];
    snprintf(path,sizeof(path),"%s/.owner.json",dir);
    json_auto_t *tag=read_json(path);
    return !strcmp(str(tag,"job"),job) && !strcmp(str(tag,"kind"),"epass-install-v1");
}

int job_workspace(json_t *req, char work[WORKDIR])
{
    bool sd=!strcmp(str(req,"storage"),"sd");
    const char *job=str(req,"job");
    snprintf(work,WORKDIR,"%s/%s",sd ? SD_QUEUE : QUEUE,job);
    if (sd) {
        char boot[38];
        if (!boot_id(boot) || !on_card(req,mount_id(),boot) || !owned_stage(work,job)) return ESTALE;
    }
    return 0;
}

static bool upload_name(const char *name)
{
    if (!strcmp(name,"image.eppk") || !strcmp(name,"image.eppk.part")) return true;
    const char *prefix[]={".epass-usb-", ".epass-upload-"};
    for (unsigned i=0;i<2;i++) {
        size_t n=strlen(prefix[i]);
        if (!strncmp(name,prefix[i],n) && name[n] && strlen(name+n)<=16 &&
            strspn(name+n,"0123456789abcdef")==strlen(name+n)) return true;
    }
    return false;
}

static bool temporary(const char *name, const char *prefix)
{
    return !strncmp(name,prefix,strlen(prefix)) && strlen(name+strlen(prefix))==6;
}

static int clean_work(const char *dir, bool sd)
{
    DIR *d=opendir(dir);
    if (!d) return errno==ENOENT ? 0 : errno;
    struct dirent *entry;
    int rc=0;
    while ((entry=readdir(d))) {
        const char *name=entry->d_name;
        if (upload_name(name) || temporary(name,".owner.json.")) {
            if (unlinkat(dirfd(d),name,0) && errno!=ENOENT) rc=errno;
        } else if (temporary(name,"extract-") || temporary(name,"simulate-")) {
            char path[PATHBUF];
            snprintf(path,sizeof(path),"%s/%s",dir,name);
            if (run(NULL,"/bin/rm","-r",path)) rc=EIO;
        }
    }
    if (sd && !rc && unlinkat(dirfd(d),".owner.json",0) && errno!=ENOENT) rc=errno;
    closedir(d);
    if (sd && !rc && rmdir(dir) && errno!=ENOENT) rc=errno;
    return rc;
}

int clean_stage(json_t *req)
{
    char work[WORKDIR];
    int rc=job_workspace(req,work);
    return rc ? rc : clean_work(work,!strcmp(str(req,"storage"),"sd"));
}

static void drop_receipt(const char *job)
{
    char dir[WORKDIR];
    snprintf(dir,sizeof(dir),QUEUE "/%s",job);
    DIR *d=opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e=readdir(d))) {
        const char *p=e->d_name;
        if (!strcmp(p,"request.json") || !strcmp(p,"status.json") ||
            temporary(p,"request.json.") || temporary(p,"status.json."))
            unlinkat(dirfd(d),p,0);
    }
    closedir(d);
    rmdir(dir);
}

static int64_t uptime_seconds(void)
{
    struct timespec now;
    return clock_gettime(CLOCK_BOOTTIME,&now) ? 0 : now.tv_sec;
}

/* Called with the queue locked. A worker inherits its per-job lease, so
 * neither expiration nor receipt pruning can race a running transaction. */
struct receipt { char job[33]; struct timespec time; };

static bool older(struct timespec a, struct timespec b)
{
    return a.tv_sec==b.tv_sec ? a.tv_nsec<b.tv_nsec : a.tv_sec<b.tv_sec;
}

static int reap_queue(DIR *queue, bool boot)
{
    struct receipt keep[HISTORY];
    size_t count=0;
    int open_jobs=0;
    char current[38]={0};
    bool known=boot_id(current);
    int64_t now=uptime_seconds();
    struct dirent *e;
    while ((e=readdir(queue))) {
        const char *job=e->d_name;
        if (!job_id(job)) continue;
        int lease=openat(dirfd(queue),job,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC);
        if (lease<0) continue;
        if (flock(lease,LOCK_EX|LOCK_NB)) { close(lease); open_jobs++; continue; }
        char dir[WORKDIR], path[PATHBUF];
        snprintf(dir,sizeof(dir),QUEUE "/%.32s",job);
        snprintf(path,sizeof(path),"%s/request.json",dir);
        json_auto_t *req=read_json(path);
        json_int_t start=json_integer_value(json_object_get(req,"started"));
        bool expired=boot || (known && *str(req,"boot") && strcmp(str(req,"boot"),current)) ||
                     (start>0 && now>start && now-start>=UPLOAD_TTL);
        snprintf(path,sizeof(path),"%s/status.json",dir);
        json_auto_t *status=read_json(path);
        struct stat st;
        bool exists=!lstat(path,&st);
        if (exists && (!status || yes(status,"pending") || !json_is_boolean(json_object_get(status,"pending")))) {
            /* A pending job without a lease is interrupted. Use the same
             * terminal response as poll, including the full-volume fallback. */
            close(lease);
            json_auto_t *q=json_pack("{s:s,s:s}","action","poll","job",job);
            json_auto_t *out=json_object();
            if (!manage(q,out) && !yes(out,"pending")) clean_work(dir,false);
            continue;
        }
        if (!exists || yes(status,"dispatchFailed")) {
            if (expired) {
                if (!clean_work(dir,false)) drop_receipt(job);
            } else open_jobs++;
        } else {
            if (boot) clean_work(dir,false);
            size_t i=count;
            if (i==HISTORY) {
                i=0;
                for (size_t j=1;j<count;j++) if (older(keep[j].time,keep[i].time)) i=j;
                if (older(st.st_mtim,keep[i].time)) {
                    drop_receipt(job);
                    close(lease);
                    continue;
                }
                drop_receipt(keep[i].job);
            } else count++;
            memcpy(keep[i].job,job,33);
            keep[i].time=st.st_mtim;
        }
        close(lease);
    }
    return open_jobs;
}

/* Only run this on a fresh mount/prepare under the SD lock. A stale job's
 * worker never touches a replacement card. A card removed mid-transfer can
 * reclaim its own marked directory after reinsertion, even after a reboot. */
static void reap_sd(json_int_t mount, const char *boot)
{
    DIR *d=opendir(SD_QUEUE);
    if (!d) return;
    struct dirent *e;
    while ((e=readdir(d))) {
        const char *job=e->d_name;
        if (!job_id(job)) continue;
        char dir[WORKDIR], file[PATHBUF];
        snprintf(dir,sizeof(dir),SD_QUEUE "/%.32s",job);
        if (!owned_stage(dir,job)) continue;
        snprintf(file,sizeof(file),QUEUE "/%.32s",job);
        int lease=open(file,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC);
        if (lease<0 && errno!=ENOENT) continue;
        if (lease>=0 && flock(lease,LOCK_EX|LOCK_NB)) { close(lease); continue; }
        snprintf(file,sizeof(file),QUEUE "/%.32s/request.json",job);
        json_auto_t *req=read_json(file);
        snprintf(file,sizeof(file),QUEUE "/%.32s/status.json",job);
        json_auto_t *status=read_json(file);
        if (!on_card(req,mount,boot) || (status && !yes(status,"pending") && !yes(status,"dispatchFailed")))
            clean_work(dir,true);
        if (lease>=0) close(lease);
    }
    closedir(d);
}

static int sd_lock(void)
{
    int fd=open(SD_LOCK,O_RDWR|O_CLOEXEC|O_CREAT,0600);
    if (fd>=0 && flock(fd,LOCK_EX|LOCK_NB)) { close(fd); return -1; }
    return fd;
}

void recover_jobs(bool boot)
{
    DIR *q=opendir(QUEUE);
    if (!q) return;
    if (!flock(dirfd(q),LOCK_EX|LOCK_NB)) {
        reap_queue(q,boot);
        int lock=sd_lock();
        if (lock>=0) {
            json_int_t mount=mount_id();
            char id[38];
            if (mount && boot_id(id)) reap_sd(mount,id);
            close(lock);
        }
    }
    closedir(q);
}

static int prepare_locked(DIR *queue, json_t *req, json_t *resp, bool sd)
{
    const char *job=str(req,"job");
    char boot[38], dir[WORKDIR], work[WORKDIR], file[PATHBUF];
    if (!boot_id(boot)) return EIO;
    json_int_t mount=sd ? mount_id() : -1;
    if (!mount) return ENODEV;
    if (sd && ((json_object_get(req,"mount") && json_integer_value(json_object_get(req,"mount"))!=mount) ||
               (json_object_get(req,"boot") && strcmp(str(req,"boot"),boot)))) return ESTALE;
    if (reap_queue(queue,false)>=MAX_OPEN) return EBUSY;
    if (sd) reap_sd(mount,boot);
    json_t *bytes=json_object_get(req,"bytes");
    if (bytes && (!json_is_integer(bytes) || json_integer_value(bytes)<0)) return EINVAL;
    /* No incoming bytes for remove. Keep it available on a nearly full card. */
    int err=sd && bytes ? free_space("/sd",json_integer_value(bytes),true) : 0;
    if (err) return err;
    snprintf(dir,sizeof(dir),QUEUE "/%s",job);
    snprintf(work,sizeof(work),"%s/%s",sd ? SD_QUEUE : QUEUE,job);
    if (mkdir(dir,0700)) return errno;
    bool created=false;
    if (sd) {
        err=mkdirs(SD_QUEUE);
        if (!err && mkdir(work,0700)) err=errno;
        if (!err) {
            created=true;
            json_auto_t *tag=json_pack("{s:s,s:s}","job",job,"kind","epass-install-v1");
            snprintf(file,sizeof(file),"%s/.owner.json",work);
            err=atomic_json(file,tag,true);
        }
    }
    json_object_set_new(req,"mount",json_integer(mount));
    json_object_set_new(req,"started",json_integer(uptime_seconds()));
    put(req,"boot",boot);
    snprintf(file,sizeof(file),"%s/request.json",dir);
    if (!err) err=atomic_json(file,req,true);
    if (err) {
        if (created && mount_id()==mount) clean_work(work,true);
        drop_receipt(job);
        return err;
    }
    snprintf(file,sizeof(file),"%s/image.eppk",work);
    put(resp,"stage",file);
    return 0;
}

int prepare_job(json_t *req, json_t *resp)
{
    int err=mkdirs(QUEUE);
    if (err) return err;
    DIR *queue=opendir(QUEUE);
    if (!queue) return errno;
    bool sd=!strcmp(str(req,"storage"),"sd");
    int lock=-1;
    if (flock(dirfd(queue),LOCK_EX) || (sd && (lock=sd_lock())<0)) err=EBUSY;
    else err=prepare_locked(queue,req,resp,sd);
    if (lock>=0) close(lock);
    closedir(queue);
    return err;
}

int discard_job(json_t *req)
{
    const char *job=str(req,"job");
    char dir[WORKDIR], path[PATHBUF];
    snprintf(dir,sizeof(dir),QUEUE "/%s",job);
    int lease=open(dir,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC);
    if (lease<0) return errno;
    int err=flock(lease,LOCK_EX|LOCK_NB) ? EBUSY : 0;
    snprintf(path,sizeof(path),"%s/status.json",dir);
    struct stat st;
    if (!err && (!lstat(path,&st) || errno!=ENOENT)) err=EBUSY;
    int lock=-1;
    if (!err && !strcmp(str(req,"storage"),"sd") && (lock=sd_lock())<0) err=EBUSY;
    if (!err) err=clean_stage(req);
    if (!err) drop_receipt(job);
    if (lock>=0) close(lock);
    close(lease);
    return err;
}
