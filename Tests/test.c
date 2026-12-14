#include "../Core/link.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
typedef struct { int fd, status; ll_cancel *c; ll_result r; char error[256]; } Server;
static void *serve(void *p){Server *s=p;s->status=ll_serve_once(s->fd,123456,s->c,&s->r,s->error,sizeof(s->error));return NULL;}
static void *cancel_soon(void *p){struct timespec t={0,300000000};nanosleep(&t,NULL);ll_cancel_set(p);return NULL;}
int main(void){char err[256]={0};Server s={0};s.c=ll_cancel_new();s.fd=ll_listener(0,err,sizeof(err));assert(s.fd>=0);struct sockaddr_in a;socklen_t n=sizeof(a);assert(getsockname(s.fd,(void*)&a,&n)==0);uint16_t port=ntohs(a.sin_port);pthread_t thread;ll_cancel *c=ll_cancel_new();ll_result r;
assert(pthread_create(&thread,NULL,serve,&s)==0);assert(ll_client("127.0.0.1",port,123456,5,c,&r,err,sizeof(err))==0);pthread_join(thread,NULL);assert(s.status==1);assert(r.upload.bytes==s.r.upload.bytes&&r.download.bytes==s.r.download.bytes);assert(r.upload.bytes>0&&r.download.bytes>0&&r.upload.seconds>=4.9&&r.download.seconds>=4.9);assert(r.upload.full_seconds>=4&&r.download.full_seconds>=4);assert(r.rtt_min_ms<=r.rtt_avg_ms&&r.rtt_p95_ms<=r.rtt_max_ms);printf("PASS bidirectional; bytes upload=%llu download=%llu; loopback only %.2f / %.2f Mbps\n",(unsigned long long)r.upload.bytes,(unsigned long long)r.download.bytes,r.upload.mbps,r.download.mbps);
assert(pthread_create(&thread,NULL,serve,&s)==0);assert(ll_client("127.0.0.1",port,123455,5,c,&r,err,sizeof(err))<0);pthread_join(thread,NULL);assert(s.status==-1&&strstr(err,"PIN"));puts("PASS wrong PIN");
assert(ll_client("8.8.8.8",port,123456,5,c,&r,err,sizeof(err))<0);puts("PASS non-local address rejected");
assert(pthread_create(&thread,NULL,serve,&s)==0);pthread_t stopper;assert(pthread_create(&stopper,NULL,cancel_soon,c)==0);assert(ll_client("127.0.0.1",port,123456,5,c,&r,err,sizeof(err))<0);pthread_join(stopper,NULL);pthread_join(thread,NULL);assert(s.status==-1);puts("PASS cancellation during transfer");ll_cancel_free(c);
assert(pthread_create(&thread,NULL,serve,&s)==0);ll_cancel_set(s.c);pthread_join(thread,NULL);assert(s.status==0);puts("PASS server cancellation while waiting");ll_close(s.fd);ll_cancel_free(s.c);return 0;}
