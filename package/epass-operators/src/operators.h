#ifndef EPASS_OPERATORS_H
#define EPASS_OPERATORS_H
#include <stdbool.h>
#include <stddef.h>
#include <jansson.h>

#ifndef OPERATOR_CACHE
#define OPERATOR_CACHE "/run/epass-operators"
#endif
bool component(const char *s);
bool sd_mounted(void);
int open_source(int dir, const char *path);
const char *asset_root(bool sd);
int hash_stream(int fd, char hex[65], size_t limit);
json_t *config(int dir);
json_t *entry_record(int dir, const char *name, bool sd);
int write_json(const char *path, json_t *value);
int publish_index(json_t *catalog);
json_t *read_index(void);
int rescan_index(const char *store);
int take_lock(void);
int package_command(const char *request);
int package_rescan(const char *storage, bool hotplug);
int package_watch(void);
int recover_stages(bool sd);
#endif
