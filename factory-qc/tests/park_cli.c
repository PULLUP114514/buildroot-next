#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <unistd.h>

#define ioctl mock_ioctl
#define getrandom mock_random
#define usleep mock_sleep
#define main unused_cli_main
static int mock_ioctl(int,unsigned long,...);
static ssize_t mock_random(void *, size_t, unsigned);
static int mock_sleep(useconds_t);
#include "../qc-spi.c"
#undef main

static int recognized, quiet, corrupted, stop_writes;
static uint8_t spi_next[16], touch_nonce[8], sequence;
static int mock_sleep(useconds_t us) { (void)us; return 0; }
static ssize_t mock_random(void *out,size_t length,unsigned flags)
{
    (void)flags;
    memset(out,++sequence,length);
    return (ssize_t)length;
}
static int mock_ioctl(int fd,unsigned long op,...)
{
    (void)fd;
    va_list args;
    va_start(args,op);
    void *data=va_arg(args,void *);
    va_end(args);
    if (op==SPI_IOC_WR_MODE) return 0;
    if (op==SPI_IOC_MESSAGE(1)) {
        struct spi_ioc_transfer *x=data;
        const uint8_t *tx=(const void *)(uintptr_t)x->tx_buf;
        memcpy((void *)(uintptr_t)x->rx_buf,spi_next,16);
        memset(spi_next,0,sizeof(spi_next));
        if (!memcmp(tx,"QCE1",4)) { stop_writes++; quiet=1; }
        if (recognized) {
            if (!memcmp(tx,"QCI1",4)) memcpy(spi_next,"QCT1",4);
            if (!memcmp(tx,"QCE1",4)) memcpy(spi_next,"QCA1",4);
            memcpy(spi_next+4,tx+4,12);
            if (corrupted && !memcmp(tx,"QCE1",4)) spi_next[4]^=1;
        }
        return 16;
    }
    assert(op==I2C_RDWR);
    struct i2c_rdwr_ioctl_data *x=data;
    if (x->nmsgs==1) {
        assert(x->msgs[0].len==13 && x->msgs[0].buf[0]==0xe0 &&
               !memcmp(x->msgs[0].buf+1,"QCE1",4));
        stop_writes++; quiet=1;
        memcpy(touch_nonce,x->msgs[0].buf+5,8);
    } else {
        assert(x->nmsgs==2 && x->msgs[0].buf[0]==0 && x->msgs[1].len==64);
        uint8_t *frame=x->msgs[1].buf;
        memset(frame,0,64); memcpy(frame,"TK\1\x40",4);
        if (recognized) memcpy(frame+57,quiet?"QCE":"QCR",3);
        if (quiet) memcpy(frame+32,touch_nonce,8);
        if (corrupted) frame[32]^=1;
    }
    return (int)x->nmsgs;
}
int main(void)
{
    char *spi[]={"qc-spi","--park-c3","/dev/null"};
    assert(unused_cli_main(3,spi)==2 && stop_writes==0);
    assert(park_touch(0)==2 && stop_writes==0);
    recognized=1;
    assert(unused_cli_main(3,spi)==0 && stop_writes==1);
    assert(unused_cli_main(3,spi)==0 && stop_writes==2);
    quiet=0;
    assert(park_touch(0)==0 && stop_writes==3);
    assert(park_touch(0)==0 && stop_writes==4);
    corrupted=1;
    assert(park_touch(0)==1);
    assert(unused_cli_main(3,spi)==1);
    return 0;
}
