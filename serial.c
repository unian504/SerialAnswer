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

uint64_t gettime();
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
    uint8_t len;
    int retry;
}tx;
static void done(tx*a,uint8_t*buf,int flen);
void txinit(tx *a)
{
    a->used=0;
    a->seq=0;
    a->retry=0;
    a->sendtime=0;
    a->len=0;
    memset(a->frame,0,sizeof(a->frame));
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
int timelimit(tx*a,serialport *b,uint64_t now)
{
    if(!a->used) return 0;
    if(now-a->sendtime<300) return 0;
    if(a->retry>=3)
        {
            printf("%d timeout\n",a->seq);
            txinit(a);
            return -1;
        }
    a->retry++;
    int n=serialwrite(b,a->frame,a->len);
    if(n!=a->len) 
    {
        perror("write");
        txinit(a);
        return -1;
    }
    a->sendtime=gettime();
    return 0;
}


int assemble(uint8_t *buf,uint8_t type,uint8_t seq,uint8_t len,uint8_t *data)
{
    buf[0] = first;
    buf[1] = second;
    buf[2]= third;
    buf[3] = type;
    buf[4] = seq;
    buf[5] = len;
    if(len>0) memcpy(buf+6,data,len);
    uint16_t c = crc(buf+2,4+len);
    buf[6+len] =c&0xFF;
    buf[7+len] =c>>8;
    return 8+len;
}
int send(tx *a,uint8_t type,uint8_t seq,uint8_t len,uint8_t *data,serialport *b)
{
    if(a->used)
    {
        printf("busy\n");
        return -1;
    }
    int flen=assemble(a->frame,type,seq,len,data);
    a->used=1;
    a->seq=seq;
    a->len=flen;
    a->retry=0;
    int n=serialwrite(b,a->frame,flen);
    if(n!=flen) perror("write");
    a->sendtime=gettime();
    printf("tx:");
    for(int i = 0; i < flen; i++) printf("%02x ",a->frame[i]);
    printf("\n");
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
    return s[4];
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
int parse(tx*t,ringbuf*a,statejudge *b,uint64_t now)
{
    uint8_t i;
    if(!ringbufread(a,&i)) return 0;
    if(b->state==search)
    {
        if(b->got==0)
        {
            if(i==first)
            {
                b->got=1;
                b->frame[0]=i;
                b->time=now;
            }
        }
        else
        {
            if(i==second)
            {
                b->got=2;
                b->state=get;
                b->time=now;
                b->frame[1]=i;
            }
            else if(i==first)
            {
                b->got=1;
                b->frame[0]=i;
                b->time=now;
            }
            else statejudgeinit(b);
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
        if(b->got==6)
        {
            b->len = i;
            b->need=b->len+8;
        }
        if(b->got==b->need)
        {
            done(t,b->frame,b->got);
            statejudgeinit(b);
            return 1;
        }
    
    }  
    return 1;
}
uint16_t getu16(uint8_t *s)
{
    return (uint16_t)s[0]|(uint16_t)(s[1]<<8);
}
float getf32(uint8_t *s)
{
    float t;
    memcpy(&t,s,4);
    return t;
}
void putu16(uint8_t *s,uint16_t t)
{
    s[0]=t&0xFF;
    s[1]=t>>8;
}
static void done(tx*a,uint8_t*buf,int flen)
{
    uint8_t seq = getseq(buf);
    uint8_t type =buf[3];
    uint8_t len = buf[5];
    printf("rx:");
    for(int i = 0; i < flen; i++)
    {
        printf("%02x ",buf[i]);
    }
    int n=txrelase(a,seq);
    if(n) printf("%d release\n",seq);
}
int main() 
{
    serialport s;
    tx t;
    ringbuf r;
    statejudge st;
    uint8_t tmp[512];
    uint8_t seq=1;
    unsigned int type;
    if(serialopen(&s,"/dev/pts/2")!=0)
    {
        perror("open");
        return -1;
    }
    while(1)
    {
        if(scanf("%x",&type)!=1) break;
        if(type==0) break;
        txinit(&t);
        ringbufinit(&r);
        statejudgeinit(&st);
        if(send(&t,type,seq,0,NULL,&s)==-1)
      {
         serialclose(&s);
         return 1;
      }
      seq++;
      while(t.used)
      {
        int n=read(s.fd,tmp,512);
        if(n>0) ringbufwrite(&r,tmp,n);
        while(parse(&t,&r,&st,gettime()))
        {}
        if(timelimit(&t,&s,gettime())==-1)
        {
            serialclose(&s);
            return 1;
        }
      }
    }
    serialclose(&s);
    return 0;
}