#define _GNU_SOURCE
#include "packages.h"
#include <dirent.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>

static int only_directory(const char *base, char *name, size_t capacity)
{
    DIR *dir=opendir(base);
    if (!dir) return errno;
    struct dirent *e;
    int rc=EBADMSG;
    while ((e=readdir(dir))) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        struct stat st;
        if (!rc || strlen(e->d_name)>=capacity ||
            fstatat(dirfd(dir),e->d_name,&st,AT_SYMLINK_NOFOLLOW) || !S_ISDIR(st.st_mode)) {
            rc=EBADMSG;
            break;
        }
        strcpy(name,e->d_name);
        rc=0;
    }
    closedir(dir);
    return rc;
}

static int stage_record(const char *stage, const char *file, json_t *rom, json_t **record)
{
    char path[PATHBUF], sub[16], id[41];
    if (only_directory(stage,sub,sizeof(sub)) ||
        (strcmp(sub,"app") && strcmp(sub,"components"))) return EBADMSG;
    snprintf(path,sizeof(path),"%s/%s",stage,sub);
    if (only_directory(path,id,sizeof(id)) || !valid_id(id)) return EBADMSG;
    snprintf(path,sizeof(path),"%s/%s/%s",stage,sub,id);
    if (!valid_tree(path)) return EBADMSG;
    char *raw=NULL;
    if (run(&raw,APK,"--no-network","--allow-untrusted","adbdump","--format","json",file)) return EBADMSG;
    json_auto_t *header=raw ? json_loads(raw,0,NULL) : NULL;
    free(raw);
    json_t *info=json_object_get(header,"info");
    if (json_object_get(info,"replaces") || json_object_get(info,"provides") ||
        json_object_get(info,"install-if") || json_object_get(header,"scripts")) return EBADMSG;
    *record=json_object();
    int rc=package_record(*record,stage,sub,id,info,rom);
    if (rc) return rc;
    if (!strcmp(sub,"app")) {
        struct stat st;
        snprintf(path,sizeof(path),"%s/app/%s/%s",stage,id,str(*record,"entry"));
        if (lstat(path,&st) || !S_ISREG(st.st_mode) || access(path,X_OK)) return EBADMSG;
    }
    return 0;
}

static int apk_action(const char *root, const char *file, json_t *record, bool simulate, bool reinstall)
{
    const char *args[] = {APK,"--root",root,"--no-network","--no-cache","--sync","--allow-untrusted",
                          "--repositories-file","/dev/null","--arch",EPASS_ARCH,
                          file?"add":"del","--no-scripts",
                          file?"--initdb":str(record,"package"), file?(reinstall?"--reinstall":"--upgrade"):NULL,
                          BASE "/platform.eppk",file,simulate?"--simulate":NULL,NULL};
    return execute(NULL,args);
}

static const char *supervisor(const char *id)
{
    if (!strcmp(id,"usb")) return "/etc/init.d/S99usbaio";
    if (!strcmp(id,"files")) return "/etc/init.d/S98epnfiles";
    if (!strcmp(id,"drm_app") || !strcmp(id,"fonts")) return "/etc/init.d/S01app";
    return NULL;
}

static int change(json_t *req, json_t *result)
{
    const char *storage=str(req,"storage"), *job=str(req,"job"), *action=str(req,"action");
    bool sd=!strcmp(storage,"sd"), remove=!strcmp(action,"remove"), preview=!strcmp(action,"plan");
    json_int_t mount=json_integer_value(json_object_get(req,"mount"));
    if (sd && (!mount || mount!=mount_id())) return ESTALE;
    const char *root=sd ? SD : NAND;
    int rc = mkdirs(root);
    if (rc) return rc;
    char file[PATHBUF], tmp[] = STATE "/extract-XXXXXX", dir[PATHBUF], marker[PATHBUF];
    snprintf(file,sizeof(file),QUEUE "/%s/image.eppk",job);
    json_auto_t *record=NULL;
    json_auto_t *rom=read_json(BUILTINS);
    json_t *builtins=json_object_get(rom,"items");
    if (!valid_rom(rom)) return EBADMSG;
    json_auto_t *db=installed(root,builtins);
    if (!db) return EIO;
    if (!remove) {
        const char *local=str(req,"local");
        if (*local) {
            struct stat source;
            if (lstat(local,&source) || !S_ISREG(source.st_mode)) return EINVAL;
            if (json_object_get(req,"localMount") &&
                mount_id()!=json_integer_value(json_object_get(req,"localMount"))) return ESTALE;
            if (run(NULL,"/bin/cp",local,file)) return EIO;
        }
        struct stat st;
        if (lstat(file,&st) || !S_ISREG(st.st_mode) || !st.st_size) return EINVAL;
        struct statvfs space;
        if (statvfs(root,&space) || (uint64_t)space.f_bavail*space.f_frsize < (uint64_t)st.st_size + 262144)
            return ENOSPC;
        if (!mkdtemp(tmp)) return errno;
        rc=run(NULL,APK,"--no-network","--allow-untrusted","extract","--destination",tmp,file);
        if (!rc) rc=stage_record(tmp,file,builtins,&record);
        run(NULL,"/bin/rm","-r",tmp);
        if (rc) return rc;
    } else {
        record=json_incref(lookup(db,str(req,"id"),NULL));
        if (!record) return ENOENT;
    }
    const char *id=str(record,"id");
    bool app=!strcmp(str(record,"kind"),"app");
    json_t *builtin=lookup(builtins,id,NULL);
    const char *scope=str(req,"scope");
    if (*scope && strcmp(scope,builtin?"system":"app")) return ENOTSUP;
    if (!remove && sd && (!app || !yes(record,"sd") || builtin)) return ENOTSUP;
    json_t *prior=lookup(db,id,NULL);
    if (!remove) {
        size_t n;
        json_t *r;
        EACH(builtins,n,r) {
            if (r == builtin) continue;
            if (!strcmp(str(r,"package"),str(record,"package")) ||
                (app && !strcasecmp(str(r,"uuid"),str(record,"uuid")))) return EEXIST;
        }
        EACH(db,n,r) {
            if (r==prior) continue;
            if (!strcmp(str(r,"package"),str(record,"package")) ||
                (app && !strcasecmp(str(r,"uuid"),str(record,"uuid")))) return EEXIST;
        }
        if (prior && *str(prior,"uuid") && strcmp(str(prior,"uuid"),str(record,"uuid"))) return EEXIST;
    }
    snprintf(dir,sizeof(dir),"%s/%s/%s",root,app?"app":"components",id);
    snprintf(marker,sizeof(marker),"%s/.pending-%s",root,id);
    put(result,"id",id);
    put(result,"name",str(record,"name"));
    put(result,"version",str(record,"version"));
    if (app) put(result,"app_ver",str(record,"app_ver"));
    put(result,"description",str(record,"description"));
    put(result,"storage",storage);
    put(result,"scope",builtin?"system":"app");
    if (*str(req,"targetVersion") && strcmp(str(req,"targetVersion"),str(record,"version"))) return ESTALE;
    if (*str(req,"targetPackage") && strcmp(str(req,"targetPackage"),str(record,"package"))) return ESTALE;
    const char *target=str(record,"version");
    const char *current=str(prior,"version");
    bool pinned=builtin && prior && selected_override(prior,builtin);
    if (builtin && (!prior || (!pinned && !newer(current,str(builtin,"version")))))
        current=str(builtin,"version");
    bool below_rom=!remove && builtin && newer(str(builtin,"version"),target);
    bool downgrade=!remove && *current && newer(current,target);
    put(result,"currentVersion",current);
    put(result,"package",str(record,"package"));
    json_object_set_new(result,"downgrade",json_boolean(downgrade));
    if (*str(req,"fromVersion") && strcmp(str(req,"fromVersion"),current)) return ESTALE;
    if (!preview && downgrade && !yes(req,"allowDowngrade")) return EALREADY;
    const char *service=app || !builtin ? NULL : supervisor(id);
    if (service) put(result,"restart",service);
    if (sd && mount_id()!=mount) return ESTALE;
    bool reinstall=prior && !strcmp(action,"repair") &&
                   !strcmp(str(prior,"version"),str(record,"version"));
    if (!remove) {
        char database[PATHBUF], scratch[] = STATE "/simulate-XXXXXX";
        snprintf(database,sizeof(database),"%s/lib/apk/db/installed",root);
        if (access(database,F_OK) && errno==ENOENT) {
            /* --simulate opens a read-only database, even with --initdb. */
            if (!mkdtemp(scratch)) return errno;
            rc=run(NULL,APK,"--root",scratch,"--arch",EPASS_ARCH,"--no-network","--no-cache",
                   "add","--initdb","--no-scripts");
            if (!rc) rc=apk_action(scratch,file,record,true,reinstall);
            run(NULL,"/bin/rm","-r",scratch);
        } else rc=apk_action(root,file,record,true,reinstall);
        if (rc) return rc;
    }
    if (preview) return 0;
    if (!service && in_use(dir)) return EBUSY;
    if (service) {
        sleep(1);
        if (!strcmp(service,"/etc/init.d/S01app") &&
            run(NULL,"/bin/pidof","app_720")) return EBUSY;
        if (run(NULL,service,"stop")) {
            run(NULL,service,"start");
            return EBUSY;
        }
        for (int i=0;i<20 && in_use(dir);++i) usleep(100000);
    }
    if (in_use(dir)) rc=EBUSY;
    if (!rc) rc=atomic_json(marker,req,true);
    bool marked=!rc, applied=false;
    if (!rc && prior) rc=refresh();
    if (!rc && sd && mount_id()!=mount) rc=ESTALE;
    if (!rc) {
        rc=apk_action(root,remove?NULL:file,record,false,reinstall);
        applied=!rc;
        json_object_set_new(result,"applied",json_boolean(applied));
    }
    if (!rc && sd && mount_id()!=mount) rc=ESTALE;
    if (!rc && builtin) rc=set_override(record,builtin,below_rom);
    if (!rc) rc=refresh_candidate(marker);
    if (!rc) {
        json_auto_t *cat=read_json(CATALOG);
        json_t *items=json_object_get(cat,"items");
        json_t *item=lookup(items,id,storage);
        if (!json_is_array(items) || (remove ? item!=NULL :
            !item || strcmp(str(item,"version"),target) ||
            !strcmp(str(item,"state"),"repair") || !strcmp(str(item,"state"),"incompatible")))
            rc=EBADMSG;
    }
    if (!rc && sd && mount_id()!=mount) rc=ESTALE;
    if (!rc) json_object_set_new(result,"verified",json_true());
    if (!rc && service && run(NULL,service,"start")) rc=EIO;
    if (!rc && unlink(marker)) rc=errno;
    if (!rc) {
        sync();
        json_object_set_new(result,"activated",json_true());
    } else {
        if (marked) {
            /* Revert live selection to the safe copy. Keep the journal
             * until the user has a verified replacement or removal. */
            json_object_set_new(result,"recoveryRequired",json_true());
            if (refresh()) json_object_set_new(result,"refreshFailed",json_true());
        }
        if (service) run(NULL,service,"start");
        if (applied) {
            put(result,"message",remove ? "包已移除，收尾未完成。请检查目录和服务，勿重复移除" :
                "包已写入，校验或启用未完成。请检查目录和服务，必要时使用修复");
        }
    }
    if (!service && run(NULL,"/usr/bin/epassctl","app","reload_list") && !rc) {
        json_object_set_new(result,"reloadPending",json_true());
        put(result,"message","包变更已完成，主界面未刷新，请重新打开应用列表");
    }
    return rc;
}

static bool job_id(const char *s)
{
    return strlen(s)==32 && strspn(s,"0123456789abcdef")==32;
}

static int worker(json_t *req, const char *status)
{
    int lock=open(RUN "/lock",O_RDWR|O_CLOEXEC|O_CREAT,0600);
    int sdlock=-1, err=lock<0 || flock(lock,LOCK_EX) ? EBUSY : 0;
    json_auto_t *result=json_object();
    if (!err && (!strcmp(str(req,"storage"),"sd") || json_object_get(req,"localMount"))) {
        sdlock=open("/var/run/sdmount.lock",O_RDWR|O_CLOEXEC|O_CREAT,0600);
        if (sdlock<0 || flock(sdlock,LOCK_EX)) err=EBUSY;
    }
    if (err) json_object_set_new(result,"dispatchFailed",json_true());
    else err=change(req,result);
    if (sdlock>=0) close(sdlock);
    json_object_set(result,"request",req);
    put(result,"job",str(req,"job"));
    json_object_set_new(result,"pending",json_false());
    json_object_set_new(result,"error",json_integer(err));
    if (err && !*str(result,"message")) put(result,"message",err==EALREADY ? "downgrade confirmation required" : strerror(err));
    char image[PATHBUF];
    snprintf(image,sizeof(image),QUEUE "/%s/image.eppk",str(req,"job"));
    if (!yes(result,"dispatchFailed")) unlink(image);
    int rc=atomic_json(status,result,true);
    if (lock>=0) close(lock);
    return rc;
}

/* An exclusive directory lock survives fork and is released on every exit,
 * including a worker killed before its terminal status could be written. */
static int submit(json_t *req, json_t *resp, const char *state, int lease, bool active)
{
    const char *job=str(req,"job");
    bool poll=!strcmp(str(req,"action"),"poll");
    struct stat st;
    if (!lstat(state,&st)) {
        json_auto_t *old=read_json(state);
        bool valid=json_is_object(old) && !strcmp(str(old,"job"),job) &&
                   json_is_boolean(json_object_get(old,"pending"));
        if (!valid || (yes(old,"pending") && !active)) {
            if (active) return EAGAIN;
            if (valid) json_object_update(resp,old);
            put(resp,"job",job);
            json_object_set_new(resp,"pending",json_false());
            json_object_set_new(resp,"error",json_integer(valid ? EINTR : EBADMSG));
            put(resp,"message","interrupted or damaged job; inspect the catalog and use a new job");
            /* Poll must still report a terminal state if storage is full. */
            atomic_json(state,resp,true);
            return 0;
        }
        if (!poll && !json_equal(json_object_get(old,"request"),req)) return EEXIST;
        if (poll || active || !yes(old,"dispatchFailed")) {
            json_object_update(resp,old);
            return 0;
        }
    } else if (errno!=ENOENT || poll) return errno;
    if (active) return EAGAIN;
    json_object_set(resp,"request",req);
    json_object_set_new(resp,"pending",json_true());
    put(resp,"job",job);
    int rc=atomic_json(state,resp,true);
    pid_t pid=rc ? -1 : fork();
    if (pid<0) {
        if (!rc) rc=errno;
        json_object_set_new(resp,"pending",json_false());
        json_object_set_new(resp,"dispatchFailed",json_true());
        json_object_set_new(resp,"error",json_integer(rc));
        put(resp,"message",strerror(rc));
        atomic_json(state,resp,true);
        return rc;
    }
    if (pid) return 0;
    setsid();
    int log=open(RUN "/jobs.log",O_WRONLY|O_APPEND|O_CREAT,0600);
    int null=open("/dev/null",O_RDWR);
    if (log<0) log=null;
    dup2(null,0); dup2(log,1); dup2(log,2);
    for (int i=3;i<256;i++) if (i!=lease) close(i);
    _exit(worker(req,state));
}

static int job_status(json_t *req, json_t *resp, const char *dir, const char *state)
{
    int lease=open(dir,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC);
    if (lease<0) return errno;
    bool active=flock(lease,LOCK_EX|LOCK_NB)!=0;
    int rc=active && errno!=EWOULDBLOCK ? errno : submit(req,resp,state,lease,active);
    close(lease);
    return rc;
}

int manage(json_t *req, json_t *resp)
{
    const char *action=str(req,"action"), *job=str(req,"job"), *storage=str(req,"storage");
    if (!strcmp(action,"catalog")) {
        put(resp,"path",CATALOG);
        return access(CATALOG,R_OK) ? ENOENT : 0;
    }
    if (!strcmp(action,"prefer")) {
        const char *uuid=str(req,"uuid");
        if (strlen(uuid)!=36 || strspn(uuid,"0123456789abcdefABCDEF-")!=36 ||
            (strcmp(storage,"nand") && strcmp(storage,"sd"))) return EINVAL;
        int fd=open(RUN "/lock",O_RDWR|O_CREAT|O_CLOEXEC,0600);
        if (fd<0 || flock(fd,LOCK_EX|LOCK_NB)) { if (fd>=0) close(fd); return EBUSY; }
        json_auto_t *choices=read_json(STATE "/preferred.json");
        if (!choices) choices=json_object();
        put(choices,uuid,storage);
        int err=mkdirs(STATE);
        if (!err) err=atomic_json(STATE "/preferred.json",choices,true);
        if (!err) err=refresh();
        close(fd);
        if (!err) run(NULL,"/usr/bin/epassctl","app","reload_list");
        return err;
    }
    if (!job_id(job)) return EINVAL;
    char dir[256], state[320], stage[320], file[320];
    snprintf(dir,sizeof(dir),QUEUE "/%s",job);
    snprintf(state,sizeof(state),"%s/status.json",dir);
    snprintf(stage,sizeof(stage),"%s/image.eppk",dir);
    snprintf(file,sizeof(file),"%s/request.json",dir);
    if (!strcmp(action,"poll")) return job_status(req,resp,dir,state);
    if (strcmp(storage,"sd") && strcmp(storage,"nand")) return EINVAL;
    if (!strcmp(action,"prepare")) {
        json_int_t mount=!strcmp(storage,"sd") ? mount_id() : -1;
        if (!mount) return ENODEV;
        if (mkdirs(QUEUE)) return EIO;
        if (mkdir(dir,0700)) return errno;
        json_object_set_new(req,"mount",json_integer(mount));
        if (mount > 0) {
            char boot[38];
            FILE *f=fopen("/proc/sys/kernel/random/boot_id","r");
            bool got=f && fgets(boot,sizeof(boot),f);
            if (f) fclose(f);
            if (!got) return EIO;
            put(req,"boot",boot);
        }
        int err=atomic_json(file,req,true);
        if (err) return err;
        put(resp,"stage",stage);
        return 0;
    }
    if (strcmp(action,"install") && strcmp(action,"plan") && strcmp(action,"repair") && strcmp(action,"remove"))
        return EINVAL;
    json_auto_t *prep=read_json(file);
    if (!prep || strcmp(storage,str(prep,"storage"))) return EINVAL;
    if (strcmp(str(prep,"scope"),str(req,"scope"))) return EINVAL;
    json_object_set(req,"mount",json_object_get(prep,"mount"));
    if (!strcmp(storage,"sd")) {
        char boot[38];
        FILE *f=fopen("/proc/sys/kernel/random/boot_id","r");
        bool same=f && fgets(boot,sizeof(boot),f) && !strcmp(boot,str(prep,"boot"));
        if (f) fclose(f);
        if (!same) return ESTALE;
    }
    return job_status(req,resp,dir,state);
}
