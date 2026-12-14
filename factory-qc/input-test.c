#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 3 && !(argc == 4 && strcmp(argv[3], "--watch") == 0))
        return 1;
    int slide = strcmp(argv[1], "slide") == 0;
    int watching = argc == 4;
    struct pollfd dev = { .fd = open(argv[2], O_RDONLY), .events = POLLIN };
    if (dev.fd < 0)
        return 1;
    int down = 0, cancel = 0, low = 1024, high = -1;
    int contacts = 0, releases = 0, samples = 0, widest = 0;
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    do {
        if (poll(&dev, 1, 250) > 0) {
            struct input_event ev;
            if (read(dev.fd, &ev, sizeof(ev)) != sizeof(ev))
                return 1;
            if (ev.type == EV_KEY && ev.code == (slide ? BTN_TOUCH : KEY_0)) {
                if (ev.value == 1) {
                    down = 1;
                    contacts++;
                    low = 1024;
                    high = -1;
                } else if (ev.value == 0 && down) {
                    releases++;
                    if (high - low > widest) widest = high - low;
                    if (!slide || (!cancel && high - low >= 512)) {
                        if (slide)
                            printf("slide PASS press+release X min=%d max=%d span=%d\n", low, high, high - low);
                        else
                            puts("press PASS KEY_0 down+up");
                        return 0;
                    }
                    down = 0;
                }
            }
            if (slide && ev.type == EV_ABS && ev.code == ABS_MISC)
                cancel = !!(ev.value & 4);
            if (slide && down && ev.type == EV_ABS && ev.code == ABS_X) {
                samples++;
                if (ev.value < low) low = ev.value;
                if (ev.value > high) high = ev.value;
            }
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (now.tv_sec - start.tv_sec < (watching ? 600 : 15));
    printf("%s TIMEOUT down=%d contacts=%d releases=%d X_samples=%d widest=%d\n",
           slide ? "slide" : "press", down, contacts, releases, samples, widest);
    return 1;
}
