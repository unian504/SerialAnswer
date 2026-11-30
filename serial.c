#include<stdio.h>
#include<stdlib.h>
#include<string.h>
#include<termio.h>
#include<unistd.h>
#include<fcntl.h>
#include<errno.h>
#include<stdint.h>
#define baudrate B115200
#define first 0XA5
#define second 0X5A
#define third 0X03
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
int serialread(serialport *a, uint8_t *buf, uint16_t len)
{
    return read(a->fd, buf, len);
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
int complete(uint8_t *buf,uint8_t type,uint8_t seq,uint8_t len,uint8_t *data)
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
int main() 
{
    serialport a;
    if(serialopen(&a, "/dev/pts/0") == 0) {
        printf("serial open success\n");
    }
    serialclose(&a);
    return 0;
}