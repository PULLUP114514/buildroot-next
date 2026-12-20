/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <string.h>
#include <sys/xattr.h>

int main(int argc, char **argv)
{
    const char value[] = "data\0attribute";
    char buf[sizeof(value)];
    if (argc == 2 && !strcmp(argv[1], "set")) {
        assert(!setxattr("/mnt/user", "user.test", value, sizeof(value), 0));
        assert(!setxattr("/mnt/opaque", "trusted.overlay.opaque", "y", 1, 0));
    }
    assert(getxattr("/mnt/user", "user.test", buf, sizeof(buf)) == sizeof(value));
    assert(!memcmp(buf, value, sizeof(value)));
    assert(getxattr("/mnt/opaque", "trusted.overlay.opaque", buf, sizeof(buf)) == 1);
    assert(buf[0] == 'y');
}
