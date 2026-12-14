#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static void emit(int fd, unsigned short type, unsigned short code, int value)
{
    struct input_event event = { .type = type, .code = code, .value = value };
    if (write(fd, &event, sizeof(event)) != sizeof(event)) {
        perror("write input_event");
        exit(1);
    }
}

static void touch(int fd, int x, int flags, int down)
{
    emit(fd, EV_ABS, ABS_X, x);
    emit(fd, EV_ABS, ABS_MISC, flags);
    emit(fd, EV_KEY, BTN_TOUCH, down);
    emit(fd, EV_SYN, SYN_REPORT, 0);
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int await_idle_frame(int fd, int x)
{
    /* Align with the physical slider's idle poll so it won't truncate a hold. */
    touch(fd, x, 2, 1);
    long long deadline = now_ms() + 1500;
    int released = 0;
    for (;;) {
        int left = (int)(deadline - now_ms());
        struct pollfd p = { .fd = fd, .events = POLLIN };
        if (left <= 0 || poll(&p, 1, left) <= 0) break;
        struct input_event e;
        if (read(fd, &e, sizeof(e)) != sizeof(e)) break;
        if (e.type == EV_KEY && e.code == BTN_TOUCH && e.value == 0) released = 1;
        if (released && e.type == EV_SYN && e.code == SYN_REPORT) return 0;
    }
    touch(fd, x, 0, 0);
    fprintf(stderr, "Missing idle release from slider\n");
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3 || (strcmp(argv[2], "probe") && strcmp(argv[2], "prev") &&
        strcmp(argv[2], "next") && strcmp(argv[2], "tap") && strcmp(argv[2], "hold") &&
        strcmp(argv[2], "side"))) {
        fprintf(stderr, "Usage: %s /dev/input/eventN probe|prev|next|tap|hold|side\n", argv[0]);
        return 2;
    }
    const char *action = argv[2];
    int fd = open(argv[1], (!strcmp(action, "probe") ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    char name[128] = {0};
    if (fd < 0 || ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0) {
        perror(argv[1]);
        return 1;
    }
    if (!strcmp(action, "probe")) {
        puts(name);
        return 0;
    }
    unsigned char keys[KEY_MAX / 8 + 1] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0) {
        perror("EVIOCGBIT");
        return 1;
    }
    if (!strcmp(action, "side")) {
        if (!(keys[KEY_0 / 8] & (1u << (KEY_0 % 8))) || !strcmp(name, "CH32 touch slider")) {
            fprintf(stderr, "%s does not match the side-key device\n", name);
            return 1;
        }
        emit(fd, EV_KEY, KEY_0, 1);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        usleep(80000);
        emit(fd, EV_KEY, KEY_0, 0);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        return 0;
    }
    struct input_absinfo axis, flags;
    if (strcmp(name, "CH32 touch slider") || !(keys[BTN_TOUCH / 8] & (1u << (BTN_TOUCH % 8))) ||
        ioctl(fd, EVIOCGABS(ABS_X), &axis) < 0 || axis.maximum <= axis.minimum ||
        ioctl(fd, EVIOCGABS(ABS_MISC), &flags) < 0) {
        fprintf(stderr, "%s does not match the CH32 slider\n", name);
        return 1;
    }
    int range = axis.maximum - axis.minimum;
    int x = axis.minimum + range / 2;
    int hold = !strcmp(action, "hold");
    if (hold && await_idle_frame(fd, x)) return 1;
    touch(fd, x, 1, 1);
    usleep(hold ? 800000 : 80000);
    if (!strcmp(action, "prev") || !strcmp(action, "next")) {
        x += !strcmp(action, "prev") ? -range / 5 : range / 5;
        touch(fd, x, 1, 1);
        usleep(70000);
    }
    touch(fd, x, 0, 0);
    return 0;
}
