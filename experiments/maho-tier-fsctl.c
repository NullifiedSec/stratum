#include <sys/mount.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv){
 if(argc==2&&!strcmp(argv[1],"bootstrap")){
  if(mount("proc","/proc","proc",0,0)||mount("sysfs","/sys","sysfs",0,0)||mount("devtmpfs","/dev","devtmpfs",0,0)){perror("bootstrap");return 1;}return 0;}
 if(argc==3&&!strcmp(argv[1],"detach")){if(umount2(argv[2],0)){perror("detach");return 1;}return 0;}
 if(argc==5&&(!strcmp(argv[1],"attach")||!strcmp(argv[1],"attachro"))){
  if(mount(argv[3],argv[4],argv[2],!strcmp(argv[1],"attachro")?MS_RDONLY:0,0)){perror("attach");return 1;}return 0;}
 return 2;
}