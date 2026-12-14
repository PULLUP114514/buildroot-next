#include <errno.h>
#include <fcntl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/spi/spidev.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <unistd.h>

static int exchange(int fd, uint8_t tx[16], uint8_t rx[16])
{
    struct spi_ioc_transfer xfer={.tx_buf=(uintptr_t)tx,.rx_buf=(uintptr_t)rx,
        .len=16,.speed_hz=500000,.bits_per_word=8};
    return ioctl(fd,SPI_IOC_MESSAGE(1),&xfer)==16;
}
static int challenge(int fd,const char *req_id,const char *ack_id)
{
    uint8_t req[16],dummy[16]={0},reply[16]={0};
    memcpy(req,req_id,4);
    if (getrandom(req+4,12,GRND_NONBLOCK)!=12) { perror("getrandom"); return 1; }
    for (int attempt=0;attempt<5;attempt++) {
        if (!exchange(fd,req,reply)) { perror("SPI request"); return 1; }
        usleep(!memcmp(req_id,"QCE1",4)?120000:20000);
        if (!exchange(fd,dummy,reply)) { perror("SPI reply"); return 1; }
        if (!memcmp(reply,ack_id,4) && !memcmp(reply+4,req+4,12)) {
            printf("C3 SRAM SPI0 mode0 500kHz %.4s nonce=",ack_id);
            for (unsigned i=4;i<16;i++) printf("%02x",reply[i]);
            puts(""); return 0;
        }
        usleep(20000);
    }
    fputs("C3 SRAM SPI0 随机挑战不匹配，回包=",stderr);
    for (unsigned i=0;i<sizeof(reply);i++) fprintf(stderr,"%02x",reply[i]);
    fputc('\n',stderr);
    return 1;
}

static int touch_frame(int fd,uint8_t frame[64])
{
    uint8_t reg=0;
    struct i2c_msg msg[]={
        {.addr=0x2a,.len=1,.buf=&reg},
        {.addr=0x2a,.flags=I2C_M_RD,.len=64,.buf=frame}
    };
    struct i2c_rdwr_ioctl_data io={.msgs=msg,.nmsgs=2};
    return ioctl(fd,I2C_RDWR,&io)==2 && !memcmp(frame,"TK\1\100",4) &&
           !memcmp(frame+8,frame+60,4);
}

static int park_touch(int fd)
{
    uint8_t frame[64],request[13]={0xe0,'Q','C','E','1'};
    if (!touch_frame(fd,frame) ||
        (memcmp(frame+57,"QCR",3) && memcmp(frame+57,"QCE",3))) return 2;
    if (getrandom(request+5,8,GRND_NONBLOCK)!=8) { perror("getrandom"); return 1; }
    struct i2c_msg msg={.addr=0x2a,.len=sizeof(request),.buf=request};
    struct i2c_rdwr_ioctl_data io={.msgs=&msg,.nmsgs=1};
    if (ioctl(fd,I2C_RDWR,&io)!=1) { perror("CH32 stop"); return 1; }
    for (unsigned i=0;i<40;i++) {
        usleep(10000);
        if (touch_frame(fd,frame) && !memcmp(frame+57,"QCE",3) &&
            !memcmp(frame+32,request+5,8)) { puts("CH32 SRAM QCE"); return 0; }
    }
    return 1;
}

int main(int argc,char **argv)
{
    if (argc!=2 && argc!=3) return 1;
    int fd=open(argv[argc-1],O_RDWR|O_CLOEXEC);
    if (fd<0) { perror("QC device"); return 1; }
    if (argc==3 && !strcmp(argv[1],"--park-touch")) return park_touch(fd);
    uint8_t mode=SPI_MODE_0;
    if (ioctl(fd,SPI_IOC_WR_MODE,&mode)<0) { perror("SPI mode"); return 1; }
    if (argc==2) return challenge(fd,"QCS1","QCR1");
    if (strcmp(argv[1],"--park-c3")) return 1;
    if (challenge(fd,"QCI1","QCT1")) return 2;
    return challenge(fd,"QCE1","QCA1");
}
