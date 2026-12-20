/* For the dynamically linked host tools in test_sd_format.py only. */
#define _GNU_SOURCE
#include <sys/stat.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <stdarg.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <unistd.h>

void sync(void) {}

int ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (request == BLKGETDISKSEQ || request == BLKRRPART) {
        struct stat st;
        if (fstat(fd,&st) || !S_ISREG(st.st_mode)) {
            errno=ENOTTY;
            return -1;
        }
        if (request == BLKGETDISKSEQ)
            *(unsigned long long *)arg=strtoull(getenv("SEQUENCE"),NULL,10);
        return 0;
    }
    return syscall(SYS_ioctl,fd,request,arg);
}
