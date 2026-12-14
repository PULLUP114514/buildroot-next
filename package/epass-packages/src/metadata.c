#include "packages.h"
#include <ctype.h>

static bool string_list(json_t *values)
{
    size_t i;
    json_t *value;
    if (!json_is_array(values)) return false;
    EACH(values,i,value) {
        if (!json_is_string(value) || !json_string_length(value)) return false;
    }
    return true;
}

static bool uuid_valid(const char *uuid)
{
    if (strlen(uuid)!=36) return false;
    for (int i=0; i<36; i++) {
        if (i==8 || i==13 || i==18 || i==23) {
            if (uuid[i]!='-') return false;
        } else if (!isxdigit((unsigned char)uuid[i])) return false;
    }
    return true;
}

static bool app_version(const char *v)
{
    if (!*v || strlen(v)>31) return false;
    for (const char *s=v; *s; s++) {
        if (isdigit((unsigned char)*s)) continue;
        if (*s!='.' || s==v || !s[1] || s[-1]=='.') return false;
    }
    return true;
}

int app_metadata(json_t *row, const char *path)
{
    char config[PATHBUF], number[32];
    if (snprintf(config,sizeof(config),"%s/appconfig.json",path)>=(int)sizeof(config)) return ENAMETOOLONG;
    json_auto_t *cfg=read_json(config);
    json_t *release=json_object_get(cfg,"app_ver");
    const char *version=str(cfg,"app_ver"), *uuid=str(cfg,"uuid");
    if (json_is_integer(release)) {
        snprintf(number,sizeof(number),"%" JSON_INTEGER_FORMAT,json_integer_value(release));
        version=number;
    }
    const char *exe=str(cfg,"executable"), *type=str(cfg,"type");
    if (!*exe) exe=str(json_object_get(cfg,"executable"),"file");
    json_t *extensions=json_object_get(cfg,"extensions");
    if (json_integer_value(json_object_get(cfg,"version"))!=2 || !uuid_valid(uuid) ||
        !*exe || strchr(exe,'/') || !strcmp(exe,".") || !strcmp(exe,"..") ||
        (strcmp(type,"fg") && strcmp(type,"fg_ext") && strcmp(type,"bg")) ||
        (extensions && !string_list(extensions)))
        return EBADMSG;
    if (!app_version(version)) {
        if (*str(row,"package")) return EBADMSG;
        version="未知";
    }
    const char *name=str(cfg,"name"), *desc=str(cfg,"description");
    put(row,"name",*name ? name : str(row,"id"));
    put(row,"description",*desc ? desc : "(无描述)");
    put(row,"app_ver",version);
    put(row,"type",type);
    put(row,"entry",exe);
    put(row,"icon",str(cfg,"icon"));
    char normalized[37];
    for (int i=0; i<=36; i++) normalized[i]=tolower((unsigned char)uuid[i]);
    put(row,"uuid",normalized);
    json_t *support=json_object_get(cfg,"compatibility");
    if (support) json_object_set(row,"compatibility",support);
    if (extensions) json_object_set(row,"extensions",extensions);
    else json_object_set_new(row,"extensions",json_array());
    json_object_set_new(row,"sd",json_boolean(strcmp(type,"bg")!=0));
    return 0;
}

int package_record(json_t *row, const char *root, const char *sub, const char *id,
                   json_t *info, json_t *rom)
{
    char expected[64], path[PATHBUF];
    bool app=!strcmp(sub,"app");
    if ((!app && strcmp(sub,"components")) || !valid_id(id) || !strcmp(id,"platform")) return EBADMSG;
    snprintf(expected,sizeof(expected),"epass-%s",id);
    for (char *s=expected; *s; s++) if (*s=='_') *s='-';
    const char *version=str(info,"version");
    if (strcmp(str(info,"name"),expected) || !*version) return EBADMSG;
    json_t *builtin=lookup(rom,id,NULL);
    put(row,"id",id);
    put(row,"package",expected);
    put(row,"version",version);
    put(row,"kind",app?"app":"component");
    put(row,"name",builtin ? str(builtin,"name") : id);
    put(row,"description",str(info,"description"));
    if (app) {
        if (snprintf(path,sizeof(path),"%s/app/%s",root,id)>=(int)sizeof(path)) return ENAMETOOLONG;
        int rc=app_metadata(row,path);
        if (rc) return rc;
        const char *v=str(row,"app_ver");
        size_t n=strlen(v);
        if (strncmp(version,v,n) || strncmp(version+n,"-r",2) || !version[n+2] ||
            version[n+2+strspn(version+n+2,"0123456789")]) return EBADMSG;
    } else if (!builtin) return ENOTSUP;
    if (builtin) {
        json_object_set_new(row,"sd",json_false());
        if (strcmp(str(builtin,"kind"),str(row,"kind")) ||
            strcmp(str(builtin,"package"),expected) || strcmp(str(builtin,"uuid"),str(row,"uuid")))
            return EEXIST;
    }
    return package_compatibility(row,info);
}

static bool package_location(json_t *contents, char sub[16], char id[41])
{
    /* Hyphens and underscores both become '-' in apk names. Only file ownership
       preserves the original application directory, even if its files are gone. */
    size_t i;
    json_t *file;
    char prefix[64];
    if (!json_array_size(contents)) return false;
    EACH(contents,i,file) {
        const char *name=json_string_value(file);
        if (!name) return false;
        if (!i) {
            if (sscanf(name,"%15[^/]/%40[^/]/",sub,id)!=2 || !valid_id(id)) return false;
            snprintf(prefix,sizeof(prefix),"%s/%s/",sub,id);
        }
        if (strncmp(name,prefix,strlen(prefix))) return false;
    }
    return true;
}

json_t *installed(const char *root, json_t *rom)
{
    char path[PATHBUF], *data=NULL;
    snprintf(path,sizeof(path),"%s/lib/apk/db/installed",root);
    if (access(path,F_OK)) return errno==ENOENT ? json_array() : NULL;
    if (run(&data,APK,"--no-network","--root",root,"--no-cache","--repositories-file",
            "/dev/null","query","--installed","--fields","name,version,description,arch,depends,tags,contents,status",
            "--format","json","*")) return NULL;
    json_auto_t *db=data ? json_loads(data,0,NULL) : NULL;
    free(data);
    if (!json_is_array(db)) return NULL;
    json_t *rows=json_array(), *entry;
    size_t i;
    EACH(db,i,entry) {
        if (!strcmp(str(entry,"name"),"epass-platform")) continue;
        char sub[16], id[41];
        if (!package_location(json_object_get(entry,"contents"),sub,id)) continue;
        json_auto_t *row=json_object();
        int rc=package_record(row,root,sub,id,entry,rom);
        if (!*str(row,"id")) continue;
        json_t *status=json_object_get(entry,"status");
        const char *first=json_string_value(json_array_get(status,0));
        if (json_array_size(status)!=1 || !first || strcmp(first,"installed")) rc=EBADMSG;
        if (rc) put(row,"state",rc==EPROTONOSUPPORT || rc==ENOTSUP || rc==EEXIST ? "incompatible":"repair");
        json_array_append(rows,row);
    }
    return rows;
}
