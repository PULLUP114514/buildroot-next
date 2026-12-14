#define _GNU_SOURCE
#include "packages.h"
#include <dirent.h>
#include <sys/file.h>

static void interrupted(void)
{
    DIR *d=opendir(QUEUE);
    if (!d) return;
    struct dirent *entry;
    while ((entry=readdir(d))) {
        if (strlen(entry->d_name)!=32) continue;
        char name[400];
        snprintf(name,sizeof(name),QUEUE "/%s/status.json",entry->d_name);
        json_auto_t *status=read_json(name);
        if (!status || yes(status,"pending")) {
            char stage[400];
            snprintf(stage,sizeof(stage),QUEUE "/%s/image.eppk",entry->d_name);
            unlink(stage);
        }
        if (!yes(status,"pending")) continue;
        json_object_set_new(status,"pending",json_false());
        json_object_set_new(status,"error",json_integer(EINTR));
        put(status,"message","interrupted; inspect the catalog and retry");
        atomic_json(name,status,true);
    }
    closedir(d);
}

int main(int argc, char **argv)
{
    if (argc<2 || mkdirs(LIVE)) return EINVAL;
    if ((argc==6 || argc==9) && !strcmp(argv[1],"local")) {
        json_auto_t *req=json_pack("{s:s,s:s,s:s}","job",argv[2],"storage",argv[3],"action","prepare");
        json_auto_t *reply=json_object();
        if (strcmp(argv[4],"install") && strcmp(argv[4],"remove")) return EINVAL;
        int rc=manage(req,reply);
        if (rc) return rc;
        put(req,"action",argv[4]);
        if (!strcmp(argv[4],"install")) {
            if (argc==9) {
                put(req,"fromVersion",argv[6]);
                put(req,"targetVersion",argv[7]);
                put(req,"targetPackage",argv[8]);
                json_object_set_new(req,"allowDowngrade",json_true());
            }
            const char *dir="/root/packages/";
            if (!strncmp(argv[5],"/sd/packages/",13)) {
                dir="/sd/packages/";
                json_int_t sd=mount_id();
                if (!sd) return ENODEV;
                json_object_set_new(req,"localMount",json_integer(sd));
            }
            if (strncmp(argv[5],dir,strlen(dir)) || strchr(argv[5]+strlen(dir),'/')) return EINVAL;
            size_t len=strlen(argv[5]);
            if (len<=5 || strcmp(argv[5]+len-5,".eppk")) return EINVAL;
            put(req,"local",argv[5]);
        } else put(req,"id",argv[5]);
        json_object_clear(reply);
        return manage(req,reply);
    }
    if (!strcmp(argv[1],"manage") && argc==3) {
        json_auto_t *req=json_loads(argv[2],JSON_REJECT_DUPLICATES,NULL);
        json_auto_t *reply=json_object();
        int err=json_object_get(req,"local") ? EINVAL : manage(req,reply);
        if (err) {
            json_object_set_new(reply,"error",json_integer(err));
            put(reply,"message",strerror(err));
        }
        return json_dumpf(reply,stdout,JSON_COMPACT) ? EIO : 0;
    }
    bool boot=!strcmp(argv[1],"boot");
    bool opportunistic=!strcmp(argv[1],"try-refresh");
    if (!boot && !opportunistic && strcmp(argv[1],"refresh") && strcmp(argv[1],"list")) return EINVAL;
    int fd=open(RUN "/lock",O_RDWR|O_CREAT|O_CLOEXEC,0600);
    if (fd<0) return errno;
    if (flock(fd,opportunistic ? LOCK_EX|LOCK_NB : LOCK_EX))
        return opportunistic && errno==EWOULDBLOCK ? 0 : errno;
    if (boot) interrupted();
    int rc=refresh();
    if (!rc && !strcmp(argv[1],"list")) {
        json_auto_t *cat=read_json(CATALOG);
        if (!cat || json_dumpf(cat,stdout,JSON_COMPACT)) return EIO;
        puts("");
    }
    if (rc) fprintf(stderr,"epass-packages: %s\n",strerror(rc));
    return rc;
}
