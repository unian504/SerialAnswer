#include<stdio.h>
#include<stdlib.h>
#include<string.h>
#include<termio.h>
#include<unistd.h>
#include<fcntl.h>
#include<errno.h>
#include<stdint.h>
#include<sys/time.h>
#define baudrate B115200
#define first 0xA5
#define second 0x5A
#define third 0x03

typedef struct {
    int fd;
    struct termios old;
}serialport;
int serialopen(serialport *a, char *dev) 
{
    a->fd = open(dev, O_RDWR | O_NOCTTY | O_NDELAY);
    if (a->fd == -1) {
        perror("open");
        return -1;
    }
    tcgetattr(a->fd, &a->old);
    struct termios new = a->old;
    cfmakeraw(&new);
    cfsetispeed(&new, baudrate);
    cfsetospeed(&new, baudrate);
    new.c_cflag |= CLOCAL | CREAD;
    new.c_cflag &= ~CRTSCTS;
    new.c_cc[VMIN] = 0;
    new.c_cc[VTIME] = 5;
    if(tcsetattr(a->fd, TCSANOW, &new) != 0) 
    {
        perror("tcsetattr");
        close(a->fd);
        return -1;
    }
    return 0;
}
int serialclose(serialport *a) {
    tcsetattr(a->fd, TCSANOW, &a->old);
    close(a->fd);
    return 0;
}
int serialwrite(serialport *a, uint8_t *buf, uint16_t len) 
{
    return write(a->fd, buf, len);
}
uint16_t crc(uint8_t *date,uint16_t len)
{
    uint16_t crc = 0xFFFF;
    uint8_t i;
    for(uint16_t j = 0; j < len; j++) 
    {
        crc^=(uint16_t)(date[j])<<8;
        for(i = 0; i < 8; i++)
        {
            if(crc & 0x8000)
            {
                crc = (crc << 1) ^ 0x1021;
            }
            else
            {
                crc = crc << 1;
            }
        }
    }
    return crc;    
}
typedef struct 
{
    uint8_t used;
    uint8_t seq;
    uint64_t sendtime;
    uint8_t frame[512];
    int retry;
}tx;
void txinit(tx *a)
{
    a->used=0;
    a->seq=0;
    a->retry=0;
    a->sendtime=0;
}
int txrelase(tx*a,uint8_t sseq)
{
    if(!a->used) return 0;
    if(a->seq==sseq)
    {
        txinit(a);
        return 1;
    }
    printf("seq error\n");
    return 0;
}
void timelimit(tx*a,serialport *b,uint64_t now)
{
    if(!a->used) return;
    if(now-a->sendtime>300)
    {
        a->retry++;
        printf("%d retry",a->seq);
        if(a->retry>3)
        {
            txinit(a);
            pritntf("%d timeout\n",a->seq);
            return;
        }

    }
}


int assemble(uint8_t *buf,uint8_t type,uint8_t seq,uint8_t len,uint8_t *data)
{
    buf[0] = first;
    buf[1] = second;
    buf[2] = type;
    buf[3] = seq;
    buf[4] = len;
    memcpy(buf+5,data,len);
    uint16_t c = crc(buf+2,5+len);
    buf[5+len] = c >> 8;
    return 5+len+2;
}
int send(tx *a,uint8_t type,uint8_t seq,uint8_t len,uint8_t *data,serialport *b)
{
    if(a->used)
    {
        printf("busy\n");
        return -1;
    }
    a->used=1;
    uint8_t buf[1024];
    assemble(buf,type,seq,len,data);
    int n=serialwrite(b,buf,assemble(buf,type,seq,len,data));
    if(n=assemble(buf,type,seq,len,data)) printf("write success\n");
    return 0;
}
typedef struct 
{
    uint8_t buf[1024];
    int re;
    int wr;
}ringbuf;
void ringbufinit(ringbuf *a)
{
    a->re=0;
    a->wr=0;
}
void ringbufwrite(ringbuf *a,uint8_t *buf,int len)
{
    int i;
    for(i = 0; i < len; i++)
    {
        a->buf[a->wr]=buf[i];
        a->wr=(a->wr+1)%1024;
    }
}
int ringbufread(ringbuf *a,uint8_t *s)
{
    if(a->wr==a->re) return 0;
    *s=a->buf[a->re];
    a->re=(a->re+1)%1024;
    return 1;
}
uint64_t gettime()
{
    struct timeval tv;
    gettimeofday(&tv,NULL);
    return tv.tv_sec*1000+tv.tv_usec/1000;
}
uint8_t getseq(uint8_t *s)
{
    return s[3];
}
typedef struct
{
    enum
    {
        search,
        get
    }state;
    uint8_t got;
    uint8_t len;
    int need;
    uint8_t frame[1024];
    uint64_t time;
}statejudge;
void statejudgeinit(statejudge *a)
{
    a->state=search;
    a->got=0;
    a->len=0;
    a->need=0;
    a->time=0;
}
int parse(ringbuf*a,statejudge *b,uint64_t now)
{
    uint8_t i;
    if(!ringbufread(a->buf,&i)) return 0;
    if(b->state==search)
    {
        if(b->got==0)
        {
            if(i==first) b->got=1;
        }
        else
        {
            if(i==second)
            {
                b->got++;
                b->state=get;
                b->time=now;
            }
            else if(i==first) b->got=1;
            else b->got=0;
        }
    }    
    else
    {
        if(now-b->time>500) 
        {
            statejudgeinit(b);
            return 1;
        }
        b->frame[b->got++]=i;
        if(b->got==5)
        {
            b->len = i;
            b->need=b->len+2;
        }
        if(b->got==b->need)
        {

            statejudgeinit(b);
            //未写完，需要写完



            
            return 1;
        }
    
    }  

}


int main() 
{
    serialport a;
    if(serialopen(&a, "/dev/pts/0") == 0) {
        printf("serial open success\n");
    }
    serialclose(&a);
    return 0;
}