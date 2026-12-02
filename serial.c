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
typedef struct
{
    uint16_t id;
    float angle[3];
    float speed;
    uint16_t threshold;
    int valid;
}rx81;
typedef struct
{
    uint16_t id;
    float actual;
    float target;
    uint16_t light[3];
    uint8_t moving;
    uint8_t score;
    uint8_t origin[4];
    int valid;
}rx82;
typedef struct 
{
   uint16_t swept[3];
   uint16_t save[3];
   uint8_t score;
   uint8_t open;
}rx83;
rx81 r81;rx82 r82;rx83 r83;
void decode81(uint8_t *p)
{
    uint16_t id=getu16(p);
    if(r81.valid&&r81.id!=id) r82.valid=0;
    r81.id=id;
    for(int i=0;i<3;i++)
    {
        r81.angle[i]=getf32(p+2+4*i);
    }
    r81.speed=getf32(p+14);
    r81.threshold=getu16(p+18);
    r81.valid=1;
    printf("rx81:%d %f %f %f %f %d\n",r81.id,r81.angle[0],r81.angle[1],r81.angle[2],r81.speed,r81.threshold);
}
void decode82(uint8_t *p)
{
    r82.id=getu16(p);
    r82.actual=getf32(p+2);
    memcpy(r82.origin,p+2,4);
    r82.target=getf32(p+6);
    for(int i=0;i<3;i++) r82.light[i]=getu16(p+10+2*i);
    r82.moving=p[16];
    r82.score=p[17];
    r82.valid=1;
    printf("rx82:%d %f %f %d %d %d %d %d\n",r82.id,r82.actual,r82.target,r82.light[0],r82.light[1],r82.light[2],r82.moving,r82.score);
}
void decodeA0(uint8_t *p)
{
    float actual=getf32(p);
    float target=getf32(p+4);
    uint8_t moving=p[8];
    printf("rxA0:%f %f %d\n",actual,target,moving);
}
void decode83(uint8_t *p)
{
    for(int i=0;i<3;i++)
    {
        r83.swept[i]=getu16(p+2*i);
        r83.save[i]=getu16(p+6+2*i);
    }
    r83.score=p[12];
    r83.open=p[13];
    printf("rx83:%d %d %d %d %d %d %d %d\n",r83.swept[0],r83.swept[1],r83.swept[2],r83.save[0],r83.save[1],r83.save[2],r83.score,r83.open);
}
int makecode(uint8_t*date,int channel)
{
    if(!r82.valid)
    {
        printf("no valid data\n");
        return -1;
    }
    date[0]=1;
    putu16(date+1,r82.id);
    date[3]=channel;
    memcpy(date+4,r82.origin,4);
    putu16(date+8,r82.light[channel-1]);
    return 10;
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
    switch(type)
    {
        case 0x81:decode81(buf+6);break;
        case 0x82:decode82(buf+6);break;
        case 0x83:decode83(buf+6);break;
        case 0xA0:decodeA0(buf+6);break;
        default:break;
    }
}
int exchange(tx*t,serialport *s,ringbuf*r,statejudge*st,uint8_t *seq,uint8_t type,uint8_t len,uint8_t*data)
{
    uint8_t tmp[512];
    int new=send(t,type,(*seq)++,len,data,s);
    if(new==-1)
    {
        txinit(t); return -1;
    }
    while(t->used)
    {
        int n=read(s->fd,tmp,sizeof(tmp));
        if(n>0) ringbufwrite(r,tmp,n);
        while(parse(t,r,st,gettime()))
        {}
        if(timelimit(t,s,gettime())==-1)
        {
            txinit(t);
            ringbufinit(r);
            statejudgeinit(st);
            return -1;
        }
    }
    return 0;
}   
float anglefix(float angle)
{
    while(angle>=360) angle-=360;
    while(angle<0) angle+=360;
    return angle;
}
int searchangle(serialport*s,tx*t,ringbuf*r,statejudge*st,uint8_t *seq,float angle)
{
    uint8_t date[4];
    angle=anglefix(angle);
    memcpy(date,&angle,4);
    if(exchange(t,s,r,st,seq,0x20,4,date)==-1)
    {
        printf("exchange0x20 error\n");
        return -1;
    }
    uint64_t start=gettime();
    while(gettime()-start<10000)
    {
        usleep(300000);
        if(exchange(t,s,r,st,seq,0x02,0,NULL)==-1)
        {
            printf("exchange0x02 error\n");
            return -1;
        }
        if(r82.valid&&r82.moving==0)
        {
            printf("actual:%f",r82.actual);
            return 0;
        }
    }
    printf("time out\n");
    return -1;
}
int searchmax(serialport*s,tx*t,ringbuf*r,statejudge*st,uint8_t *seq,int channel)
{
    if(r81.valid==0)
    {
        printf("no valid data\n");
        return -1;
    }
    int i=channel-1;
    float rough=r81.angle[i];
    printf("channel:%d rough:%f\n",channel,rough);
    if(searchangle(s,t,r,st,seq,rough)==-1) return -1;
    float base=r82.actual;
    uint16_t light=r82.light[i];
    printf("base:%f light:%d\n",base,light);
    if(light<r81.threshold)
    {
        float aim=(1000.0-light)/20.0;
        float angle1=anglefix(base+aim);
        float angle2=anglefix(base-aim);
        if(searchangle(s,t,r,st,seq,angle1)==-1) return -1;
        if(r82.light[i]<r81.threshold)
        {
            if(searchangle(s,t,r,st,seq,angle2)==-1) return -1;
        }
    }
    if(r82.light[i]<r81.threshold)
    {
        printf("searchmax failed\n");
        return -1;
    }
    printf("aimangel:%f,light:%d\n",r82.actual,r82.light[i]);
    return 0;
}


int main() 
{
    serialport s;
    tx t;
    ringbuf r;
    statejudge st;
    uint8_t tmp[512];
    uint8_t seq=40;
    unsigned int type;
    float angle;
    int channel;
    uint8_t date[64];
    txinit(&t);
    ringbufinit(&r);
    statejudgeinit(&st);
    if(serialopen(&s,"/dev/pts/0")==-1) return -1;
    while(1)
    {
        if(scanf("%x",&type)!=1) break;
        if(type==0) break;
        if(type==0x01||type==0x02||type==0x03)
        {
            if(exchange(&t,&s,&r,&st,&seq,type,0,NULL)==-1) printf("1 exchange error\n");
        }
        else if(type==0x20)
        {
            if(scanf("%f",&angle)!=1) break;
            if(searchangle(&s,&t,&r,&st,&seq,angle)==-1) printf("searchangle error\n");
        }
        else if(type==0x30)
        {
            if(scanf("%d",&channel)!=1) break;
            int len=makecode(date,channel);
            if(exchange(&t,&s,&r,&st,&seq,type,len,date)==-1) printf("exchange0x30 error\n");
        }
        else if(type==0x66)
        {
            if(scanf("%d",&channel)!=1) break;
            if(exchange(&t,&s,&r,&st,&seq,0x01,0,NULL)==-1) printf("exchange0x66 error\n");
            if(searchmax(&s,&t,&r,&st,&seq,channel)==-1) printf("searchmax error\n");
        }
        else if(type==0x40)
        {
            if(exchange(&t,&s,&r,&st,&seq,0x40,0,NULL)==-1) printf("exchange0x40 error\n");
        }
        else
        {
            printf("type error\n");
        }

    }
    serialclose(&s);
    return 0;
}