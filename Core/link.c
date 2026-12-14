#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "link.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define BLOCK 65536u
#define PINGS 20
#define MAGIC 0x574c4c31u
struct ll_cancel { atomic_bool stop; };
ll_cancel *ll_cancel_new(void){ll_cancel *c=malloc(sizeof(*c));if(c) atomic_init(&c->stop,false);return c;}
void ll_cancel_set(ll_cancel*c){if(c)atomic_store(&c->stop,true);}
void ll_cancel_free(ll_cancel*c){free(c);}
static int stopped(ll_cancel*c){return c && atomic_load(&c->stop);}
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static int fail(char*e,size_t n,const char*s){if(e&&n)snprintf(e,n,"%s",s);return -1;}
static int syserr(char*e,size_t n,const char*s){if(e&&n)snprintf(e,n,"%s: %s",s,strerror(errno));return -1;}
void ll_close(int fd){if(fd>=0)close(fd);}
static int local_ip(uint32_t ip){ip=ntohl(ip);return (ip>>24)==10||(ip>>20)==0xac1||(ip>>16)==0xc0a8||(ip>>16)==0xa9fe
#ifndef __APPLE__
||(ip>>24)==127
#endif
;}
static int configure(int fd){int flags=fcntl(fd,F_GETFL,0);if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0)return -1;int one=1;setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
#ifdef SO_NOSIGPIPE
setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one));
#endif
return 0;}
static int waitfd(int fd,short events,ll_cancel*c,double deadline,char*e,size_t n){while(!stopped(c)){if(now()>=deadline)return fail(e,n,"I/O timeout");struct pollfd p={fd,events,0};int r=poll(&p,1,100);if(r<0){if(errno==EINTR)continue;return syserr(e,n,"poll");}if(r>0){if(p.revents&events)return 0;if(p.revents&(POLLERR|POLLHUP|POLLNVAL))return fail(e,n,"Connection closed");}}return fail(e,n,"Cancelled");}
static int io(int fd,void*buf,size_t len,int sendmode,ll_cancel*c,double end,char*e,size_t n){size_t pos=0;double idle=now()+8;while(pos<len){if(stopped(c))return fail(e,n,"Cancelled");if(now()>=end)return fail(e,n,"Session timeout");if(waitfd(fd,sendmode?POLLOUT:POLLIN,c,fmin(end,idle),e,n)<0)return -1;ssize_t k;if(sendmode){
#ifdef MSG_NOSIGNAL
k=send(fd,(char*)buf+pos,len-pos,MSG_NOSIGNAL);
#else
k=send(fd,(char*)buf+pos,len-pos,0);
#endif
}else k=recv(fd,(char*)buf+pos,len-pos,0);if(k>0){pos+=(size_t)k;idle=now()+8;}else if(k==0)return fail(e,n,"Peer closed connection");else if(errno!=EINTR&&errno!=EAGAIN&&errno!=EWOULDBLOCK)return syserr(e,n,sendmode?"send":"recv");}return 0;}
static int put(int fd,uint32_t v,ll_cancel*c,double end,char*e,size_t n){v=htonl(v);return io(fd,&v,4,1,c,end,e,n);}
static int get(int fd,uint32_t*v,ll_cancel*c,double end,char*e,size_t n){if(io(fd,v,4,0,c,end,e,n)<0)return -1;*v=ntohl(*v);return 0;}
// Wire integers only, independent of machine ABI. A 64-bit value is two words.
static int put64(int f,uint64_t v,ll_cancel*c,double end,char*e,size_t n){return put(f,(uint32_t)(v>>32),c,end,e,n)<0?-1:put(f,(uint32_t)v,c,end,e,n);}
static int get64(int f,uint64_t*v,ll_cancel*c,double end,char*e,size_t n){uint32_t a,b;if(get(f,&a,c,end,e,n)<0||get(f,&b,c,end,e,n)<0)return -1;*v=((uint64_t)a<<32)|b;return 0;}
static int write_flow(int f,ll_flow*r,ll_cancel*c,double end,char*e,size_t n){if(put64(f,r->bytes,c,end,e,n)<0||put64(f,(uint64_t)llround(r->seconds*1e6),c,end,e,n)<0||put64(f,(uint64_t)llround(r->min_full_second_mbps*1000),c,end,e,n)<0||put64(f,(uint64_t)llround(r->max_gap_ms*1000),c,end,e,n)<0)return -1;return put(f,r->full_seconds,c,end,e,n);}
static int read_flow(int f,ll_flow*r,ll_cancel*c,double end,char*e,size_t n){uint64_t us,min,gap;if(get64(f,&r->bytes,c,end,e,n)<0||get64(f,&us,c,end,e,n)<0||get64(f,&min,c,end,e,n)<0||get64(f,&gap,c,end,e,n)<0||get(f,&r->full_seconds,c,end,e,n)<0)return -1;if(!us||us>120000000||!r->bytes||r->full_seconds>120)return fail(e,n,"Invalid measurement");r->seconds=us/1e6;r->mbps=r->bytes*8.0/r->seconds/1e6;r->min_full_second_mbps=min/1000.0;r->max_gap_ms=gap/1000.0;return 0;}
static int tx(int f,uint32_t seconds,ll_cancel*c,double end,char*e,size_t n){unsigned char buf[BLOCK];uint32_t x=0x17ce9531;for(size_t i=0;i<BLOCK;i++){x^=x<<13;x^=x>>17;x^=x<<5;buf[i]=(unsigned char)x;}double stop=now()+seconds;do{if(put(f,BLOCK,c,end,e,n)<0||io(f,buf,BLOCK,1,c,end,e,n)<0)return -1;}while(now()<stop);return put(f,0,c,end,e,n);}
static int rx(int f,ll_flow*r,ll_cancel*c,double end,char*e,size_t n){unsigned char buf[BLOCK];uint32_t len;uint64_t bucket=0;double start=now(),last=start,min=INFINITY;uint32_t sec=0;memset(r,0,sizeof(*r));for(;;){if(get(f,&len,c,end,e,n)<0)return -1;if(len==0)break;if(len!=BLOCK)return fail(e,n,"Invalid block size");if(io(f,buf,len,0,c,end,e,n)<0)return -1;double t=now();if(r->bytes)r->max_gap_ms=fmax(r->max_gap_ms,(t-last)*1000);last=t;while(t-start>=sec+1.0){min=fmin(min,bucket*8.0/1e6);bucket=0;sec++;}bucket+=len;r->bytes+=len;}double t=now();while(t-start>=sec+1.0){min=fmin(min,bucket*8.0/1e6);bucket=0;sec++;}r->seconds=t-start;if(!r->bytes||r->seconds<=0)return fail(e,n,"Empty measurement");r->mbps=r->bytes*8.0/r->seconds/1e6;r->full_seconds=sec;r->min_full_second_mbps=sec?min:0;return 0;}
static int cmp(const void*a,const void*b){double x=*(const double*)a,y=*(const double*)b;return (x>y)-(x<y);}
int ll_listener(uint16_t port,char*e,size_t n){int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return syserr(e,n,"socket");int one=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_ANY);addr.sin_port=htons(port);if(configure(fd)<0||bind(fd,(struct sockaddr*)&addr,sizeof(addr))<0||listen(fd,4)<0){syserr(e,n,"listen");close(fd);return -1;}return fd;}
static int server_session(int f,uint32_t pin,ll_cancel*c,ll_result*r,char*e,size_t n){uint32_t magic,p,d,v;double end=now()+100;memset(r,0,sizeof(*r));if(get(f,&magic,c,end,e,n)<0||get(f,&p,c,end,e,n)<0||get(f,&d,c,end,e,n)<0)return -1;if(magic!=MAGIC||p!=pin||(d!=5&&d!=10&&d!=20)){put(f,0,c,end,e,n);return fail(e,n,"Invalid PIN or protocol");}if(put(f,MAGIC,c,end,e,n)<0)return -1;for(uint32_t i=0;i<PINGS;i++){if(get(f,&v,c,end,e,n)<0||v!=i||put(f,v,c,end,e,n)<0)return fail(e,n,"Ping failed");}if(get(f,&v,c,end,e,n)<0||v!=1)return fail(e,n,"Upload handshake failed");if(put(f,1,c,end,e,n)<0||rx(f,&r->upload,c,end,e,n)<0||write_flow(f,&r->upload,c,end,e,n)<0)return -1;if(get(f,&v,c,end,e,n)<0||v!=2)return fail(e,n,"Download handshake failed");if(tx(f,d,c,end,e,n)<0||read_flow(f,&r->download,c,end,e,n)<0)return -1;return put(f,MAGIC,c,end,e,n);}
int ll_serve_once(int listener,uint32_t pin,ll_cancel*c,ll_result*out,char*e,size_t n){while(!stopped(c)){struct pollfd p={listener,POLLIN,0};int r=poll(&p,1,100);if(r<0){if(errno==EINTR)continue;syserr(e,n,"accept poll");return -2;}if(r==0)continue;if(!(p.revents&POLLIN)){fail(e,n,"Listener closed");return -2;}struct sockaddr_in peer={0};socklen_t sz=sizeof(peer);int f=accept(listener,(struct sockaddr*)&peer,&sz);if(f<0){if(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK)continue;syserr(e,n,"accept");return -2;}if(!local_ip(peer.sin_addr.s_addr)){close(f);continue;}if(configure(f)<0){close(f);return syserr(e,n,"socket config");}r=server_session(f,pin,c,out,e,n);close(f);return stopped(c)?0:(r==0?1:-1);}return 0;}
int ll_client(const char*host,uint16_t port,uint32_t pin,uint32_t seconds,ll_cancel*c,ll_result*r,char*e,size_t n){struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_port=htons(port);if(inet_pton(AF_INET,host,&addr.sin_addr)!=1||!local_ip(addr.sin_addr.s_addr))return fail(e,n,"Enter a private IPv4 address");if(seconds!=5&&seconds!=10&&seconds!=20)return fail(e,n,"Invalid duration");memset(r,0,sizeof(*r));int f=socket(AF_INET,SOCK_STREAM,0);if(f<0)return syserr(e,n,"socket");int status=-1;double end=now()+100;uint32_t v;double samples[PINGS];if(configure(f)<0){syserr(e,n,"socket config");goto done;}if(connect(f,(struct sockaddr*)&addr,sizeof(addr))<0){if(errno!=EINPROGRESS){syserr(e,n,"connect");goto done;}if(waitfd(f,POLLOUT,c,now()+8,e,n)<0)goto done;int se=0;socklen_t sl=sizeof(se);if(getsockopt(f,SOL_SOCKET,SO_ERROR,&se,&sl)<0||se){if(se)errno=se;syserr(e,n,"connect");goto done;}}if(put(f,MAGIC,c,end,e,n)<0||put(f,pin,c,end,e,n)<0||put(f,seconds,c,end,e,n)<0||get(f,&v,c,end,e,n)<0)goto done;if(v!=MAGIC){fail(e,n,"Wrong PIN or incompatible server");goto done;}for(uint32_t i=0;i<PINGS;i++){double t=now();if(put(f,i,c,end,e,n)<0||get(f,&v,c,end,e,n)<0||v!=i){fail(e,n,"Ping failed");goto done;}samples[i]=(now()-t)*1000;r->rtt_avg_ms+=samples[i]/PINGS;if(i)r->jitter_ms+=fabs(samples[i]-samples[i-1])/(PINGS-1);}qsort(samples,PINGS,sizeof(double),cmp);r->rtt_min_ms=samples[0];r->rtt_p95_ms=samples[18];r->rtt_max_ms=samples[19];if(put(f,1,c,end,e,n)<0||get(f,&v,c,end,e,n)<0||v!=1){fail(e,n,"Upload handshake failed");goto done;}if(tx(f,seconds,c,end,e,n)<0||read_flow(f,&r->upload,c,end,e,n)<0)goto done;if(put(f,2,c,end,e,n)<0||rx(f,&r->download,c,end,e,n)<0||write_flow(f,&r->download,c,end,e,n)<0||get(f,&v,c,end,e,n)<0||v!=MAGIC)goto done;status=0;done:close(f);return status;}
