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
#define BLOCKS 4096u
#define STRIDE 262144u
#define IO 4096u
#define WORKERS 8u
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static unsigned char value(unsigned b,unsigned j){return (unsigned char)(b*31u+(b>>8)*17u+j*7u);}
static uint32_t rand32(uint32_t *s){uint32_t x=*s;x^=x<<13;x^=x>>17;x^=x<<5;return *s=x;}
struct worker {int fd, scan, failed;unsigned id,n;double *lat;};
static void *run(void *ptr){
 struct worker *w=ptr; unsigned char *buf;
 if(posix_memalign((void**)&buf,IO,IO)){w->failed=1;return NULL;}
 uint32_t rng=0x9e3779b9u^(w->id+1u)*0x85ebca6bu;
 for(unsigned i=0;i<w->n;i++){
  unsigned b;
  if(w->scan)b=i*WORKERS+w->id;
  else {unsigned p=rand32(&rng)%100u,r=rand32(&rng);
   b=p<65u?r%512u:p<90u?512u+r%1536u:2048u+r%2048u;}
  double t=now(); ssize_t n=pread(w->fd,buf,IO,(off_t)b*STRIDE);
  w->lat[i]=(now()-t)*1000.;
  if(n!=IO){perror("pread");w->failed=1;break;}
  for(unsigned j=0;j<IO;j++)if(buf[j]!=value(b,j)){fprintf(stderr,"mismatch block=%u byte=%u\n",b,j);w->failed=1;break;}
  if(w->failed)break;
 }
 free(buf);return NULL;
}
static int cmp(const void *a,const void *b){double x=*(const double*)a,y=*(const double*)b;return (x>y)-(x<y);}
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"guest-bootstrap")){
  if(mount("proc","/proc","proc",0,NULL)||mount("sysfs","/sys","sysfs",0,NULL)||mount("devtmpfs","/dev","devtmpfs",0,NULL)){perror("guest bootstrap");return 1;}return 0;}
 if(argc!=3)return 2;
 int seed=!strcmp(argv[1],"seed"), scan=!strcmp(argv[1],"scan");
 if(!seed&&!scan&&strcmp(argv[1],"mixed"))return 2;
 int fd=open(argv[2],(seed?O_RDWR:O_RDONLY)|O_DIRECT);if(fd<0){perror("open");return 1;}
 if(seed){
  unsigned char *buf;if(posix_memalign((void**)&buf,IO,IO))return 1;
  for(unsigned b=0;b<BLOCKS;b++){for(unsigned j=0;j<IO;j++)buf[j]=value(b,j);
   if(pwrite(fd,buf,IO,(off_t)b*STRIDE)!=IO){perror("seed");return 1;}}
  if(fsync(fd)){perror("fsync");return 1;}free(buf);close(fd);puts("SEED_OK");return 0;
 }
 unsigned n=scan?4096u:2048u;double *lat=calloc(n,sizeof(*lat));if(!lat)return 1;
 struct worker w[WORKERS];pthread_t th[WORKERS];double t=now();
 for(unsigned i=0;i<WORKERS;i++){w[i]=(struct worker){fd,scan,0,i,n/WORKERS,lat+i*(n/WORKERS)};if(pthread_create(&th[i],NULL,run,&w[i]))return 1;}
 int failed=0;for(unsigned i=0;i<WORKERS;i++){pthread_join(th[i],NULL);failed|=w[i].failed;}
 double elapsed=now()-t;if(failed)return 1;
 qsort(lat,n,sizeof(*lat),cmp);
 printf("RESULT %s %s ops=%u seconds=%.6f p50_ms=%.4f p95_ms=%.4f p99_ms=%.4f max_ms=%.4f verified=yes\n",argv[1],argv[2],n,elapsed,lat[(n-1)*50/100],lat[(n-1)*95/100],lat[(n-1)*99/100],lat[n-1]);
 free(lat);close(fd);return 0;
}
