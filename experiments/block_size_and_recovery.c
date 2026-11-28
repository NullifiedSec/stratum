#define _GNU_SOURCE
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <pthread.h>
#include <sys/mount.h>
#define N (32768u)
#define IO 4096u
#define WORKERS 8u
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static unsigned char value(unsigned b,unsigned j){return (unsigned char)(b*31u+(b>>8)*17u+j*7u);}
static uint32_t rng(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;}
static void fill(unsigned char *buf,unsigned b,unsigned len){for(unsigned j=0;j<len;j++)buf[j]=value(b+j/IO,j%IO);}
static int check(unsigned char *buf,unsigned b,unsigned len,int changed){for(unsigned j=0;j<len;j++){unsigned char v=changed&&b+j/IO==0?0xa5:value(b+j/IO,j%IO);if(buf[j]!=v){fprintf(stderr,"mismatch b=%u j=%u got=%u want=%u\n",b,j,buf[j],v);return 1;}}return 0;}
struct worker {int fd,seq,failed;unsigned id,n,region;double *lat;};
static void *run(void *ptr){
 struct worker *w=ptr;unsigned len=w->seq?131072u:IO;unsigned char *buf;
 if(posix_memalign((void**)&buf,IO,len)){w->failed=1;return NULL;}
 uint32_t state=0x9e3779b9u^(w->id+1u)*0x85ebca6bu;
 for(unsigned i=0;i<w->n;i++){
  unsigned b=w->seq?(i*WORKERS+w->id)*32u:w->region*2048u+rng(&state)%2048u;
  double t=now();ssize_t n=pread(w->fd,buf,len,(off_t)b*IO);w->lat[i]=(now()-t)*1000.;
  if(n!=(ssize_t)len||check(buf,b,len,0)){w->failed=1;break;}
 }
 free(buf);return NULL;
}
static int cmp(const void *a,const void *b){double x=*(const double*)a,y=*(const double*)b;return (x>y)-(x<y);}
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"guest-bootstrap")){
  if(mount("proc","/proc","proc",0,NULL)||mount("sysfs","/sys","sysfs",0,NULL)||mount("devtmpfs","/dev","devtmpfs",0,NULL)){perror("guest bootstrap");return 1;}return 0;}
 if(argc!=3)return 2;
 int seed=!strcmp(argv[1],"seed"),change=!strcmp(argv[1],"change"),verify=!strcmp(argv[1],"verify"),seq=!strcmp(argv[1],"scan"),warm=!strcmp(argv[1],"prefetch");
 int region=argv[1][0]-'A';if(!seed&&!change&&!verify&&!seq&&!warm&&(strlen(argv[1])!=1||region<0||region>7))return 2;
 int fd=open(argv[2],(seed||change?O_RDWR:O_RDONLY)|O_DIRECT);if(fd<0){perror("open");return 1;}
 if(seed||change||verify||warm){
  unsigned len=change||verify?IO:131072u;unsigned char *buf;if(posix_memalign((void**)&buf,IO,len))return 1;
  unsigned end=seed?N:warm?2048u:1u;double t=now();
  for(unsigned b=0;b<end;b+=len/IO){
   if(seed||change){if(change)memset(buf,0xa5,len);else fill(buf,b,len);if(pwrite(fd,buf,len,(off_t)b*IO)!=(ssize_t)len){perror("write");return 1;}}
   else if(pread(fd,buf,len,(off_t)b*IO)!=(ssize_t)len||check(buf,b,len,verify))return 1;
  }
  if((seed||change)&&fsync(fd)){perror("fsync");return 1;}
  printf("RESULT %s %s seconds=%.6f verified=yes\n",argv[1],argv[2],now()-t);free(buf);close(fd);return 0;
 }
 unsigned n=seq?1024u:2048u;double *lat=calloc(n,sizeof(*lat));if(!lat)return 1;
 struct worker w[WORKERS];pthread_t th[WORKERS];double t=now();
 for(unsigned i=0;i<WORKERS;i++){w[i]=(struct worker){fd,seq,0,i,n/WORKERS,(unsigned)region,lat+i*(n/WORKERS)};if(pthread_create(&th[i],NULL,run,&w[i]))return 1;}
 int failed=0;for(unsigned i=0;i<WORKERS;i++){pthread_join(th[i],NULL);failed|=w[i].failed;}
 if(failed)return 1;
 double elapsed=now()-t;qsort(lat,n,sizeof(*lat),cmp);
 printf("RESULT %s %s ops=%u seconds=%.6f p50_ms=%.4f p95_ms=%.4f p99_ms=%.4f max_ms=%.4f verified=yes\n",argv[1],argv[2],n,elapsed,lat[(n-1)*50/100],lat[(n-1)*95/100],lat[(n-1)*99/100],lat[n-1]);
 free(lat);close(fd);return 0;
}
