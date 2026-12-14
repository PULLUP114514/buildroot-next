#include "packages.h"

static bool contains(json_t *values, json_t *needle)
{
    size_t i;
    json_t *value;
    EACH(values,i,value) if (json_equal(value,needle)) return true;
    return false;
}

static bool same_set(json_t *a, json_t *b)
{
    size_t i;
    json_t *value;
    if (!json_is_array(a) || json_array_size(a)!=json_array_size(b)) return false;
    EACH(b,i,value) if (!contains(a,value)) return false;
    return true;
}

static bool member(json_t *array, const char *value)
{
    json_auto_t *key=json_string(value);
    return contains(array,key);
}

static int read_abis(json_t *deps, json_t *abis)
{
    unsigned low=0, high=0, count=0;
    unsigned holes[256];
    size_t i;
    json_t *dep;
    if (!json_is_array(deps) || json_array_size(deps)>256) return EBADMSG;
    EACH(deps,i,dep) {
        const char *s=json_string_value(dep);
        if (!s || strlen(s)!=json_string_length(dep)) return EBADMSG;
        const char *v=strchr(s,'=');
        if (!v || !*++v || *v=='0' || strlen(v)>5 || v[strspn(v,"0123456789")]) return EBADMSG;
        unsigned n=(unsigned)strtoul(v,NULL,10);
        if (n>65535) return EBADMSG;
        if (!strncmp(s,"epass-abi=",10) && json_array_size(deps)==1) low=high=n;
        else if (!strncmp(s,"epass-abi>=",11) && !low) low=n;
        else if (!strncmp(s,"epass-abi<=",11) && !high) high=n;
        else if (!strncmp(s,"!epass-abi=",11)) holes[count++]=n;
        else return EBADMSG;
    }
    if (!low || high<low || high-low>=256 || (low==high && json_array_size(deps)!=1)) return EBADMSG;
    bool excluded[256]={false};
    for (unsigned j=0;j<count;j++) {
        unsigned v=holes[j];
        if (v<=low || v>=high || excluded[v-low]) return EBADMSG;
        excluded[v-low]=true;
    }
    for (unsigned v=low;v<=high;v++)
        if (!excluded[v-low]) json_array_append_new(abis,json_integer(v));
    return 0;
}

bool compatible(json_t *spec)
{
    json_auto_t *abi=json_integer(ABI);
    return member(json_object_get(spec,"platforms"),device_platform()) &&
           member(json_object_get(spec,"arch"),EPASS_ARCH) &&
           contains(json_object_get(spec,"abi"),abi);
}

int package_compatibility(json_t *row, json_t *info)
{
    json_auto_t *platforms=json_array(), *abis=json_array();
    json_t *cfg=json_object_get(row,"compatibility");
    json_t *tags=json_object_get(info,"tags");
    const char *arch=str(info,"arch");
    if (!*arch || read_abis(json_object_get(info,"depends"),abis)) return EBADMSG;
    if (!json_array_size(tags)) return EPROTONOSUPPORT;
    static const char prefix[]="epass-platform-";
    size_t i;
    json_t *tag;
    EACH(tags,i,tag) {
        const char *s=json_string_value(tag);
        if (!s || strlen(s)!=json_string_length(tag)) return EBADMSG;
        if (strncmp(s,prefix,sizeof(prefix)-1)) return EPROTONOSUPPORT;
        s+=sizeof(prefix)-1;
        if (*s<'a' || *s>'z' || strlen(s)>32 ||
            s[strspn(s,"abcdefghijklmnopqrstuvwxyz0123456789_-")] || member(platforms,s))
            return EBADMSG;
        json_array_append_new(platforms,json_string(s));
    }
    json_auto_t *spec=json_pack("{s:O,s:[s],s:O}","platforms",platforms,"arch",arch,"abi",abis);
    if (cfg) {
        const char *key;
        json_t *value;
        if (!json_is_object(cfg)) return EBADMSG;
        json_object_foreach(cfg,key,value) {
            json_t *field=json_object_get(spec,key);
            if (!field || !same_set(value,field)) return EBADMSG;
        }
    }
    json_object_set(row,"compatibility",spec);
    return compatible(spec) ? 0 : EPROTONOSUPPORT;
}
