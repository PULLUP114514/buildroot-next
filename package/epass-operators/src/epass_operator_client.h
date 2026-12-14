#ifndef EPASS_OPERATOR_CLIENT_H
#define EPASS_OPERATOR_CLIENT_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#ifndef EPASS_OPERATOR_TOOL
#define EPASS_OPERATOR_TOOL "/usr/bin/epass-operators"
#endif

/* The image decoder is a short-lived process so regular USB and SPI transfers
 * don't keep the codecs resident on the D1s. Exit codes carry Linux errno. */
static inline int epass_operator_query(int kind, const char *path, char *reply, size_t capacity)
{
    int channel[2], status;
    if (!capacity) return EINVAL;
    if (pipe(channel)) return errno;
    pid_t pid = fork();
    if (pid < 0) {
        int err = errno;
        close(channel[0]); close(channel[1]);
        return err;
    }
    if (!pid) {
        close(channel[0]);
        if (dup2(channel[1], STDOUT_FILENO) < 0) _exit(EIO);
        close(channel[1]);
        const char *tool = kind == 3 ? "/rom/usr/bin/epass-packages" : EPASS_OPERATOR_TOOL;
        execl(tool, tool,
              kind >= 2 ? "manage" : kind == 1 ? "thumbnail" : "catalog", path, (char *)NULL);
        _exit(errno == ENOENT ? ENOSYS : EIO);
    }
    close(channel[1]);
    size_t len = 0;
    int err = 0;
    char buf[128];
    ssize_t n;
    while ((n = read(channel[0], buf, sizeof(buf))) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            err = errno; break;
        }
        if ((size_t)n >= capacity - len) err = EMSGSIZE;
        if (!err) { memcpy(reply + len, buf, n); len += n; }
    }
    close(channel[0]);
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return errno;
    if (!WIFEXITED(status)) return EIO;
    if (WEXITSTATUS(status)) return WEXITSTATUS(status);
    if (err) return err;
    reply[len] = 0;
    return len && reply[0] == (kind >= 2 ? '{' : '/') && strlen(reply) == len ? 0 : EPROTO;
}
#endif
