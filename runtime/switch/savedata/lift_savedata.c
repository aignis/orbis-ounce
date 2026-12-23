/* SPDX-License-Identifier: GPL-2.0-or-later
 * PS4 layouts, lifecycle, CREATE/CREATE2 and error semantics adapted from
 * shadPS4 SaveData (see provenance.json). POSIX SD backend is this port's adapter. */
#include "lift_savedata.h"
#include "lift_savedata_psf.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <pthread.h>
#define SD(x) (0x809f0000u+(x))
#define CD(x) (0x80b80000u+(x))
#define EQ(x) (!strcmp(n,x))
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
#ifdef __SWITCH__
static char root[512]="sdmc:/me1/savedata";
#else
static char root[512];
#endif
static int mount_marker;
static int initialized,mounted,readonly,dialog_status,dialog_mode,dialog_result,dialog_button;
static uint64_t dialog_userdata;
static char mount_path[768],selected[32];
static uint8_t*metadata;static size_t metadata_size;static int64_t metadata_mtime;
static uint8_t*dialog_metadata;static size_t dialog_metadata_size;static int64_t dialog_metadata_mtime;
#ifdef __SWITCH__
static char app_root[512]="sdmc:/me1/ME1";
#else
static char app_root[512];
#endif
static uint32_t dialog_type,dialog_progress;
static int32_t dialog_user;
static int dialog_new_item;
#ifndef __SWITCH__
static int mount_fd=-1,system_fd=-1;
#endif
struct Handle {int fd,used,write;};
static struct Handle handles[64];
#define HANDLE_BASE 0x145800
static int valid(uint64_t s,uint64_t p,uint64_t z){return p && p<s && z<=s-p;}
static uint32_t u32(const void*p){uint32_t x;memcpy(&x,p,4);return x;}
static uint64_t u64(const void*p){uint64_t x;memcpy(&x,p,8);return x;}
static void put32(void*p,uint32_t x){memcpy(p,&x,4);}
static int text(uint8_t*g,uint64_t s,uint64_t p,char*out,size_t cap){
 if(!valid(s,p,1))return 0;size_t i;for(i=0;i<cap && i<s-p;i++){out[i]=g[p+i];if(!out[i])return 1;}return 0;
}
static int component(const char*p){size_t z=strlen(p);if(!z || z>31 || !strcmp(p,".") || !strcmp(p,".."))return 0;for(;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='@'||*p=='_'||*p=='-'||*p=='.'))return 0;return 1;}
static uint32_t sd_error(void){return errno==ENOENT?SD(8):errno==EEXIST?SD(7):errno==ENOSPC?SD(10):SD(11);}
static uint64_t kernel_error(void){switch(errno){case ELOOP:case ENOTDIR:case EISDIR:return 0x8002000d;case EFAULT:return 0x8002000e;case EINVAL:return 0x80020016;case ENOENT:return 0x80020002;case EACCES:return 0x8002000d;case EBADF:return 0x80020009;case ENOSPC:return 0x8002001c;case EEXIST:return 0x80020011;default:return 0x80020005;}}
/* The SD backend exposes no symbolic links. PC rejects links at every component. */
static int safe_stat(const char*p,struct stat*st){
#ifdef __SWITCH__
 return stat(p,st);
#else
 return lstat(p,st);
#endif
}
static int checked_chain(const char*p,int allow_missing){
 char b[1024];size_t len=strlen(p);if(!len||len>=sizeof b){errno=EINVAL;return 0;}memcpy(b,p,len+1);
 for(size_t i=1;i<=len;i++)if(b[i]=='/'||!b[i]){char saved=b[i];b[i]=0;struct stat st;
  if(b[i-1]!=':' && safe_stat(b,&st)){if(!(allow_missing&&errno==ENOENT)){b[i]=saved;return 0;}}
  else if(b[i-1]!=':' && (S_ISLNK(st.st_mode)||(saved&&!S_ISDIR(st.st_mode)))){b[i]=saved;errno=EACCES;return 0;}
  b[i]=saved;
 }return 1;
}
static int mkdir_ok(const char*p){struct stat st;if(!checked_chain(p,1))return 0;if(!mkdir(p,0777))return 1;return errno==EEXIST && !safe_stat(p,&st) && S_ISDIR(st.st_mode);}
static int saved_open(const char*p,int flags){
#ifdef __SWITCH__
 if(!checked_chain(p,1))return -1;return open(p,flags,0666);
#else
 /* Walk relative to the mounted directory descriptor; reject links atomically.
  * Host renames of the pathname cannot redirect an existing mount descriptor. */
 const char*rel=p+strlen(mount_path);while(*rel=='/')++rel;
 if(!*rel){errno=EISDIR;return -1;}
 char b[512];if(strlen(rel)>=sizeof b){errno=ENAMETOOLONG;return -1;}strcpy(b,rel);
 int dir=dup(mount_fd);if(dir<0)return -1;char*save,*part=strtok_r(b,"/",&save);int result=-1;
 while(part){char*next=strtok_r(NULL,"/",&save);if(!next){result=openat(dir,part,flags|O_NOFOLLOW,0666);break;}
  int fd=openat(dir,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)break;close(dir);dir=fd;part=next;
 }int saved=errno;close(dir);errno=saved;return result;
#endif
}
/* OrbisKernelStat ABI from shadPS4 kernel/file_system.h: 120 bytes.
 * Serialize fields explicitly; never copy the host's struct stat. */
static void put64(void*p,uint64_t v){memcpy(p,&v,8);}
static int saved_stat(const char*p,struct stat*st){
#ifdef __SWITCH__
 if(!checked_chain(p,0)){int e=errno;struct stat ignored;if(e==EACCES&&stat(p,&ignored)&&errno==ENOTDIR)e=ENOTDIR;errno=e;return -1;}return stat(p,st);
#else
 const char*rel=p+strlen(mount_path);while(*rel=='/')++rel;
 if(!*rel)return fstat(mount_fd,st);
 char b[512];if(strlen(rel)>=sizeof b){errno=ENAMETOOLONG;return -1;}strcpy(b,rel);
 int dir=dup(mount_fd);if(dir<0)return -1;char*save,*part=strtok_r(b,"/",&save);int result=-1;
 while(part){char*next=strtok_r(NULL,"/",&save);if(!next){result=fstatat(dir,part,st,AT_SYMLINK_NOFOLLOW);if(!result&&S_ISLNK(st->st_mode)){errno=EACCES;result=-1;}break;}
  int fd=openat(dir,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)break;close(dir);dir=fd;part=next;
 }int error=errno;close(dir);errno=error;return result;
#endif
}
static uint64_t stat_call(const char*p,uint8_t*out){
 struct stat st;memset(out,0,120);if(saved_stat(p,&st)){
  if(errno==ENOTDIR)return 0x80020014;if(errno==ENAMETOOLONG)return 0x8002003f;return kernel_error();
 }
 int dir=S_ISDIR(st.st_mode);if(!dir&&!S_ISREG(st.st_mode))return 0x80020005;
 put32(out+4,(uint32_t)st.st_ino);
 uint16_t mode=dir?0040777:(readonly?0100555:0100666),links=dir?2:1;
 memcpy(out+8,&mode,2);memcpy(out+10,&links,2);
 put64(out+24,st.st_atime);put64(out+40,st.st_mtime);put64(out+56,st.st_ctime);
#ifndef __SWITCH__
 put64(out+32,st.st_atim.tv_nsec);put64(out+48,st.st_mtim.tv_nsec);put64(out+64,st.st_ctim.tv_nsec);
#endif
 put64(out+72,dir?65536:(uint64_t)st.st_size);
 put64(out+80,dir?128:((uint64_t)st.st_size+511)/512);
 put32(out+88,dir||readonly?65536:32768);return 0;
}
int lift_savedata_set_root(const char*p){int r=-1;pthread_mutex_lock(&mutex);if(p && p[0]=='/' && strlen(p)<sizeof root && !mounted && !initialized && checked_chain(p,1)){strcpy(root,p);r=0;}pthread_mutex_unlock(&mutex);return r;}
static int mount_name(uint8_t*g,uint64_t s,uint64_t p){char b[16];return text(g,s,p,b,sizeof b)&&!strcmp(b,"/savedata0");}
/* 1 save namespace (even unmounted/invalid), 0 unrelated, -1 bad pointer. */
static int path(uint8_t*g,uint64_t s,uint64_t p,char*out){
 char b[512];if(!text(g,s,p,b,sizeof b)){errno=EFAULT;return -1;}
 if(strncmp(b,"/savedata0",10) || (b[10] && b[10]!='/'))return 0;
 if(!mounted){errno=ENOENT;return -1;}
 const char*q=b+10;while(*q=='/')q++;
 if(strchr(q,'\\') || strchr(q,':')){errno=EACCES;return -1;}
 char check[512];strcpy(check,q);char *save,*c=strtok_r(check,"/",&save);while(c){if(!strcmp(c,"..")||!strcmp(c,".")){errno=EACCES;return -1;}c=strtok_r(NULL,"/",&save);}
 if(snprintf(out,1024,"%s/%s",mount_path,q)>=1024){errno=ENAMETOOLONG;return -1;}return 1;
}
int lift_savedata_set_app_root(const char*p){int r=-1;pthread_mutex_lock(&mutex);
 if(p && p[0]=='/' && strlen(p)<sizeof app_root && !mounted && !initialized && checked_chain(p,1)){strcpy(app_root,p);r=0;}
 pthread_mutex_unlock(&mutex);return r;
}
static int system_dir(void){
 char folder[1024];snprintf(folder,sizeof folder,"%s/sce_sys",mount_path);
#ifdef __SWITCH__
 return mkdir_ok(folder)?0:-1;
#else
 if(mkdirat(mount_fd,"sce_sys",0777)&&errno!=EEXIST)return -1;
 system_fd=openat(mount_fd,"sce_sys",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);return system_fd<0?-1:0;
#endif
}
/* Horizon rename rejects an existing destination. Keep the old complete file
 * until the new file is synced; recover the backup after interruption. */
#ifdef __SWITCH__
static int recover_system_file(const char*target){
 char backup[1100];snprintf(backup,sizeof backup,"%s.lift-old",target);
 if(!checked_chain(target,1)||!checked_chain(backup,1))return -1;
 struct stat st;if(!stat(target,&st)){if(!S_ISREG(st.st_mode)){errno=EISDIR;return -1;}if(unlink(backup)&&errno!=ENOENT)return -1;return 0;}
 if(errno!=ENOENT)return -1;
 if(rename(backup,target)&&errno!=ENOENT)return -1;return 0;
}
static int replace_system_file(const char*tmp,const char*target){
 char backup[1100];snprintf(backup,sizeof backup,"%s.lift-old",target);
 if(recover_system_file(target))return -1;
 int moved=0;if(!rename(target,backup))moved=1;else if(errno!=ENOENT)return -1;
 if(rename(tmp,target)){int saved=errno;if(moved&&rename(backup,target))return -1;errno=saved;return -1;}
 /* Publication completed; a leftover backup is cleaned on the next access. */
 if(moved)unlink(backup);return 0;
}
#endif
static int atomic_system_write(const char*name,const uint8_t*data,size_t length){
 char temp[64];snprintf(temp,sizeof temp,".lift-%s.tmp",name);int fd;
#ifdef __SWITCH__
 char target[1024],tmp[1024];snprintf(target,sizeof target,"%s/sce_sys/%s",mount_path,name);snprintf(tmp,sizeof tmp,"%s/sce_sys/%s",mount_path,temp);
 if(!checked_chain(target,1)||!checked_chain(tmp,1))return -1;unlink(tmp);fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL,0666);
#else
 unlinkat(system_fd,temp,0);fd=openat(system_fd,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0666);
#endif
 if(fd<0)return -1;size_t done=0;int error=0;int64_t saved_mtime=metadata_mtime;
 while(done<length){ssize_t n=write(fd,data+done,length-done);if(n<0){if(errno==EINTR)continue;error=errno;break;}if(!n){error=EIO;break;}done+=(size_t)n;}
 if(!error&&fsync(fd))error=errno;
 if(!error&&!strcmp(name,"param.sfo")){struct stat st;if(fstat(fd,&st))error=errno;else saved_mtime=st.st_mtime;}
 if(close(fd)&&!error)error=errno;
#ifdef __SWITCH__
 if(!error&&replace_system_file(tmp,target))error=errno;if(error)unlink(tmp);
#else
 if(!error&&renameat(system_fd,temp,system_fd,name))error=errno;
 if(error)unlinkat(system_fd,temp,0);
#endif
 if(error){errno=error;return -1;}if(!strcmp(name,"param.sfo"))metadata_mtime=saved_mtime;return 0;
}
static int marker_exists(void){
#ifdef __SWITCH__
 char path[1024];snprintf(path,sizeof path,"%s/sce_sys/corrupted",mount_path);struct stat st;if(!safe_stat(path,&st))return 1;
#else
 struct stat st;if(!fstatat(system_fd,"corrupted",&st,AT_SYMLINK_NOFOLLOW))return 1;
#endif
 return errno==ENOENT?0:-1;
}
static int remove_marker(void){
#ifdef __SWITCH__
 char path[1024];snprintf(path,sizeof path,"%s/sce_sys/corrupted",mount_path);int r=unlink(path);
#else
 int r=unlinkat(system_fd,"corrupted",0);
#endif
 return r&&errno!=ENOENT?-1:0;
}
static int read_fd(int fd,uint8_t**data,size_t*length,size_t limit,int64_t*mtime){
 struct stat st;if(fstat(fd,&st))return -1;
 if(!S_ISREG(st.st_mode)||st.st_size<0||(uint64_t)st.st_size>limit){errno=EIO;return -1;}
 uint8_t*p=malloc(st.st_size? (size_t)st.st_size:1);if(!p){errno=ENOMEM;return -1;}
 size_t pos=0;while(pos<(size_t)st.st_size){ssize_t n=read(fd,p+pos,(size_t)st.st_size-pos);if(n<0&&errno==EINTR)continue;if(n<=0){int error=n<0?errno:EIO;free(p);errno=error;return -1;}pos+=(size_t)n;}
 *data=p;*length=pos;if(mtime)*mtime=st.st_mtime;return 0;
}
static int read_metadata(uint8_t**data,size_t*length,int64_t*mtime){
 int fd;
#ifdef __SWITCH__
 char p[1024];snprintf(p,sizeof p,"%s/sce_sys/param.sfo",mount_path);if(!checked_chain(p,0))return -1;fd=open(p,O_RDONLY);
#else
 fd=openat(system_fd,"param.sfo",O_RDONLY|O_NOFOLLOW);
#endif
 if(fd<0)return -1;int r=read_fd(fd,data,length,1024*1024,mtime),error=errno;if(close(fd)&&!r){free(*data);r=-1;error=errno;}errno=error;return r;
}
static int copy_app_icon(void){
 if(!*app_root)return 0;char p[1024];snprintf(p,sizeof p,"%s/sce_sys/save_data.png",app_root);
 if(!checked_chain(p,1))return -1;
 int fd=open(p,O_RDONLY
#ifndef __SWITCH__
 |O_NOFOLLOW
#endif
 );if(fd<0)return errno==ENOENT?0:-1;
 uint8_t*data=NULL;size_t size=0;int r=read_fd(fd,&data,&size,16*1024*1024,NULL),error=errno;
 if(close(fd)&&!r){r=-1;error=errno;}if(!r){r=atomic_system_write("icon0.png",data,size);error=errno;}free(data);errno=error;return r;
}
static uint64_t save_icon(uint8_t*g,uint64_t size,uint64_t point,uint64_t icon){
 if(!mount_name(g,size,point)||!valid(size,icon,56))return SD(0);
 if(!mounted)return SD(4);if(readonly)return SD(13);
 uint64_t buf=u64(g+icon),capacity=u64(g+icon+8),length=u64(g+icon+16);
 if(length>capacity)length=capacity;if(!buf || (length&&!valid(size,buf,length)))return SD(0);
 return atomic_system_write("icon0.png",g+buf,(size_t)length)?sd_error():0;
}
static uint64_t param_call(int set,const uint64_t*a,uint8_t*g,uint64_t size){
 uint64_t point=a[5],type=a[4],buf=a[3],length=a[2],got=set?0:a[10];
 if(!mount_name(g,size,point)||type>(set?4u:5u)||!length||!valid(size,buf,length)||(got&&!valid(size,got,8)))return SD(0);
 if(!mounted)return SD(4);if(set&&readonly)return SD(13);
 if(set){uint8_t*next=NULL;size_t count=0;int r=sd_psf_set(metadata,metadata_size,(uint32_t)type,g+buf,(size_t)length,&next,&count);if(r)return r==-2?SD(2):SD(0);
  if(atomic_system_write("param.sfo",next,count)){uint32_t error=sd_error();free(next);return error;}
  free(metadata);metadata=next;metadata_size=count;
  return 0;
 }
 size_t written=0;int r=sd_psf_get(metadata,metadata_size,(uint32_t)type,g+buf,(size_t)length,&written,metadata_mtime);if(r)return r==-2?SD(2):SD(0);if(got){uint64_t n=written;memcpy(g+got,&n,8);}return 0;
}
static uint64_t mount_save(uint8_t*g,uint64_t s,uint64_t in,uint64_t out,int v2){
 if(!initialized)return SD(1);if(!valid(s,in,v2?64:80)||!valid(s,out,64))return SD(0);
 uint32_t user=u32(g+in),mode=u32(g+in+(v2?24:40));uint64_t dp=u64(g+in+(v2?8:16)),blocks=u64(g+in+(v2?16:32));
 char dir[32];if((int32_t)user<0)return SD(17);if(!text(g,s,dp,dir,sizeof dir)||!component(dir))return SD(0);
 if((mode&3)!=1 && (mode&3)!=2)return SD(0);if((mode&4)&&(mode&32))return SD(0);if(mode&~63u)return SD(0);
 if(mounted)return SD(3);if(!*root)return SD(11);
 char parent[640],dest[768],psf[1024];snprintf(parent,sizeof parent,"%s/%u",root,user);snprintf(dest,sizeof dest,"%s/%s",parent,dir);snprintf(psf,sizeof psf,"%s/sce_sys/param.sfo",dest);
 if(!checked_chain(psf,1))return sd_error();
#ifdef __SWITCH__
 if(recover_system_file(psf))return sd_error();
#endif
 struct stat st;int exists=!safe_stat(psf,&st);if(!exists&&errno!=ENOENT)return sd_error();
 if(exists&&!S_ISREG(st.st_mode))return SD(15);
 if(exists&&(mode&4))return SD(7);if(!exists&&!(mode&(4|32)))return SD(8);
 if(!exists){if(blocks<96||blocks>32768)return SD(0);if(!mkdir_ok(root)||!mkdir_ok(parent)||!mkdir_ok(dest))return sd_error();struct statvfs space;if(statvfs(parent,&space))return sd_error();if(blocks*32768ull>(uint64_t)space.f_bavail*space.f_frsize)return SD(10);}
#ifndef __SWITCH__
 mount_fd=open(dest,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(mount_fd<0)return sd_error();
#endif
 strcpy(mount_path,dest);uint32_t error=0;
 if(system_dir()){error=sd_error();goto failed;}
#ifdef __SWITCH__
 {char icon[1024];snprintf(icon,sizeof icon,"%s/sce_sys/icon0.png",mount_path);
 if(recover_system_file(icon)){error=sd_error();goto failed;}}
#endif
 if(exists){
  if(!(mode&8)){int marker=marker_exists();if(marker){error=marker<0?sd_error():SD(15);goto failed;}}
  if(read_metadata(&metadata,&metadata_size,&metadata_mtime)){error=sd_error();goto failed;}
  int valid=sd_psf_validate(metadata,metadata_size);if(valid){error=valid==-2?SD(2):SD(15);goto failed;}
 }else {
  int r=sd_psf_new(dir,blocks,&metadata,&metadata_size);if(r){error=r==-2?SD(2):SD(15);goto failed;}
  if((mode&16)&&copy_app_icon()){error=sd_error();goto failed;}
  if(atomic_system_write("param.sfo",metadata,metadata_size)){error=sd_error();goto failed;}
  uint8_t*check=NULL;size_t count=0;if(read_metadata(&check,&count,&metadata_mtime)){error=sd_error();goto failed;}free(check);
 }
 mount_marker=!(mode&8)&&!(mode&1);
 if(mount_marker&&atomic_system_write("corrupted",NULL,0)){error=sd_error();goto failed;}
 mounted=1;readonly=(mode&1)!=0;memset(g+out,0,64);memcpy(g+out,"/savedata0",11);put32(g+out+28,(!exists&&(mode&32))?1:0);return 0;
 failed:free(metadata);metadata=NULL;metadata_size=0;
#ifndef __SWITCH__
 if(system_fd>=0)close(system_fd);system_fd=-1;close(mount_fd);mount_fd=-1;
#endif
 return error;
}

/* Same byte/block calculation as upstream GetDirectorySize, without following
 * links. SD allocation quota is not claimed to be enforced on profile writes. */
static int directory_bytes(const char*p,uint64_t*bytes){
 DIR*d=opendir(p);if(!d)return -1;int error=0;struct dirent*e;
 errno=0;while((e=readdir(d))){if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
  char q[1200];if(snprintf(q,sizeof q,"%s/%s",p,e->d_name)>=(int)sizeof q){error=ENAMETOOLONG;break;}
  struct stat st;if(safe_stat(q,&st)){error=errno;break;}
  if(S_ISDIR(st.st_mode)){if(directory_bytes(q,bytes)){error=errno;break;}}
  else if(S_ISREG(st.st_mode))*bytes+=(uint64_t)st.st_size;
  /* Ignore links and special files; never follow them for accounting. */
  errno=0;
 }if(!error)error=errno;if(closedir(d)&&!error)error=errno;errno=error;return error?-1:0;
}
struct SearchRow {char name[32];uint8_t*data;size_t length;int64_t mtime;uint64_t blocks,free_blocks;uint32_t user;};
static int row_compare(const struct SearchRow*a,const struct SearchRow*b,unsigned key){
 if(!key)return strcmp(a->name,b->name);
 if(key==3)return (a->mtime>b->mtime)-(a->mtime<b->mtime);
 if(key==1)return ((int32_t)a->user>(int32_t)b->user)-((int32_t)a->user<(int32_t)b->user);
 uint64_t x=key==1?a->user:key==2?a->blocks:a->free_blocks;
 uint64_t y=key==1?b->user:key==2?b->blocks:b->free_blocks;return (x>y)-(x<y);
}
// Upstream wildcard semantics.
static int match(const char*s,const char*p){while(*s&&*p){if(*p=='%'){do{if(match(s,p+1))return 1;}while(*s++);return 0;}if(*p!='_'&&*s!=*p)return 0;++s;++p;}while(*p=='%')++p;return !*s&&!*p;}
static uint64_t save_call(const char*n,const uint64_t*a,uint8_t*g,uint64_t s){
 uint64_t x=a[5],y=a[4];
 if(EQ("sceSaveDataInitialize")||EQ("sceSaveDataInitialize2")||EQ("sceSaveDataInitialize3")){initialized=1;return 0;}
 if(EQ("sceSaveDataTerminate")){if(mounted)return SD(3);initialized=0;return 0;}
 if(EQ("sceSaveDataMount")||EQ("sceSaveDataMount2"))return mount_save(g,s,x,y,EQ("sceSaveDataMount2"));
 if(!initialized)return SD(1);
 if(EQ("sceSaveDataSaveIcon"))return save_icon(g,s,x,y);
 if(EQ("sceSaveDataGetParam")||EQ("sceSaveDataSetParam"))return param_call(EQ("sceSaveDataSetParam"),a,g,s);
 if(EQ("sceSaveDataUmount")){if(!mount_name(g,s,x))return SD(0);if(!mounted)return SD(4);for(int i=0;i<64;i++)if(handles[i].used)return SD(3);if(mount_marker&&remove_marker())return sd_error();mount_marker=0;mounted=0;
#ifndef __SWITCH__
 close(system_fd);system_fd=-1;close(mount_fd);mount_fd=-1;
#endif
 free(metadata);metadata=NULL;metadata_size=0;return 0;}
 if(EQ("sceSaveDataDirNameSearch")){
  if(!valid(s,x,64)||!valid(s,y,56))return SD(0);uint32_t user=u32(g+x),cap=u32(g+y+16);uint64_t dst=u64(g+y+8),pattern=u64(g+x+16);
  if(cap && !valid(s,dst,(uint64_t)cap*32))return SD(0);
  uint64_t params=u64(g+y+24),infos=u64(g+y+32);unsigned key=u32(g+x+24),order=u32(g+x+28);
  if((key>3&&key!=5)||order>1||(params&&cap&&!valid(s,params,(uint64_t)cap*1328))||
     (infos&&cap&&!valid(s,infos,(uint64_t)cap*48)))return SD(0);
  if((int32_t)user<0 || u64(g+x+8))return SD(0);
  char filter[32]="";if(pattern&&!text(g,s,pattern,filter,sizeof filter))return SD(0);
  for(char*p=filter;*p;p++)if(*p>='A'&&*p<='Z')*p+=32;
  char parent[640];snprintf(parent,sizeof parent,"%s/%u",root,user);if(!checked_chain(parent,1))return sd_error();
  struct dirent**list=NULL;int entries=scandir(parent,&list,NULL,alphasort);
  if(entries<0){if(errno!=ENOENT)return sd_error();put32(g+y,0);put32(g+y+20,0);return 0;}
  struct SearchRow*rows=calloc(entries?entries:1,sizeof *rows);
  if(!rows){for(int i=0;i<entries;i++)free(list[i]);free(list);return SD(2);}
  uint32_t hits=0,set=0,error=0;
  for(int rank=0;rank<entries;rank++){
   const char*name=list[rank]->d_name;
   if(!component(name)||!strncmp(name,"sce_",4))continue;
   char lower[32];strcpy(lower,name);for(char*p=lower;*p;p++)if(*p>='A'&&*p<='Z')*p+=32;
   if(*filter&&!match(lower,filter))continue;
   char folder[1024],file[1100];snprintf(folder,sizeof folder,"%s/%s",parent,name);
   struct stat st;if(safe_stat(folder,&st)){error=sd_error();break;}if(!S_ISDIR(st.st_mode))continue;
   snprintf(file,sizeof file,"%s/sce_sys/param.sfo",folder);
   if(!checked_chain(file,1)){error=sd_error();break;}
#ifdef __SWITCH__
   if(recover_system_file(file)){error=sd_error();break;}
#endif
   int fd=open(file,O_RDONLY
#ifndef __SWITCH__
    |O_NOFOLLOW
#endif
   );if(fd<0){if(errno==ENOENT)continue;error=sd_error();break;}
   struct SearchRow*row=&rows[hits];strcpy(row->name,name);
   int r=read_fd(fd,&row->data,&row->length,1024*1024,&row->mtime),saved=errno;if(close(fd)&&!r){r=-1;saved=errno;}
   if(r){free(row->data);row->data=NULL;errno=saved;error=sd_error();break;}
   if(sd_psf_validate(row->data,row->length)||sd_psf_search(row->data,row->length,&row->blocks,&row->user)){free(row->data);row->data=NULL;error=SD(15);break;}
   uint64_t bytes=0;if(directory_bytes(folder,&bytes)){free(row->data);row->data=NULL;error=sd_error();break;}
   row->free_blocks=bytes/32768<row->blocks?row->blocks-bytes/32768:0;++hits;
  }
  /* Stable insertion sort, matching the upstream key and reverse semantics. */
  if(!error){for(uint32_t i=1;i<hits;i++){struct SearchRow v=rows[i];uint32_t j=i;while(j&&row_compare(&rows[j-1],&v,key)>0){rows[j]=rows[j-1];--j;}rows[j]=v;}
   set=hits<cap?hits:cap;for(uint32_t i=0;i<set;i++){
    struct SearchRow*row=&rows[order?hits-1-i:i];
    if(params&&sd_psf_get(row->data,row->length,0,g+params+1328ull*i,1328,NULL,row->mtime)){error=SD(15);break;}
    if(infos){uint8_t*info=g+infos+48ull*i;memcpy(info,&row->blocks,8);memcpy(info+8,&row->free_blocks,8);}
    memset(g+dst+32ull*i,0,32);memcpy(g+dst+32ull*i,row->name,strlen(row->name));
   }
  }
  for(uint32_t i=0;i<hits;i++)free(rows[i].data);free(rows);
  for(int i=0;i<entries;i++)free(list[i]);free(list);if(error)return error;
  put32(g+y,hits);put32(g+y+20,set);return 0;
 }
 /* Never report unsupported metadata, backups or cloud work as completed. */
 return SD(11);
}
/* A response is an explicit backend/UI decision, not a storage operation.
 * Saving succeeds only when subsequent guest file I/O and close succeed. */
int lift_savedata_dialog_respond(uint32_t button,const char*dir,int canceled){
 int rc=-1;pthread_mutex_lock(&mutex);
 if(dialog_status!=2 || dialog_mode==5)goto done;
 if(canceled){dialog_result=1;dialog_button=0;selected[0]=0;}
 else {
  if(button<1||button>2)goto done;
  if(dialog_mode==1){
   if(!dir||!component(dir))goto done;
   char dest[768];snprintf(dest,sizeof dest,"%s/%u/%s",root,(uint32_t)dialog_user,dir);
   struct stat st;int exists=checked_chain(dest,1)&&!safe_stat(dest,&st)&&S_ISDIR(st.st_mode);
   if(!exists && !(dialog_type==1&&dialog_new_item))goto done;
   if(exists){
    char psf[1024];snprintf(psf,sizeof psf,"%s/sce_sys/param.sfo",dest);if(!checked_chain(psf,0))goto done;
    int fd=open(psf,O_RDONLY
#ifndef __SWITCH__
     |O_NOFOLLOW
#endif
    );if(fd<0)goto done;uint8_t*data=NULL;size_t length=0;int64_t mtime=0;
    int r=read_fd(fd,&data,&length,1024*1024,&mtime);if(close(fd)&&!r)r=-1;
    if(r||sd_psf_validate(data,length)){free(data);goto done;}
    free(dialog_metadata);dialog_metadata=data;dialog_metadata_size=length;dialog_metadata_mtime=mtime;
   }
   strcpy(selected,dir);
  }
  dialog_result=0;dialog_button=(int)button;
 }
 dialog_status=3;rc=0;
 done:pthread_mutex_unlock(&mutex);return rc;
}
static uint64_t dialog_call(const char*n,const uint64_t*a,uint8_t*g,uint64_t s){
 uint64_t x=a[5];
 if(EQ("sceSaveDataDialogInitialize")){if(dialog_status)return CD(4);dialog_status=1;return 0;}
 if(EQ("sceSaveDataDialogGetStatus")||EQ("sceSaveDataDialogUpdateStatus"))return dialog_status;
 if(EQ("sceSaveDataDialogIsReadyToDisplay"))return 1;
 if(EQ("sceSaveDataDialogOpen")){
  if(dialog_status!=1&&dialog_status!=3)return CD(6);if(!valid(s,x,152))return CD(13);
  if(u64(g+x)!=48 || u32(g+x+48)!=152)return CD(10);
  uint32_t mode=u32(g+x+52),type=u32(g+x+56);if(mode<1||mode>5||type<1||type>3)return CD(10);
  uint64_t items=u64(g+x+72);if(!valid(s,items,96))return CD(10);
  int32_t user=(int32_t)u32(g+items);if(user<0)return CD(10);
  /* Cross-title data and metadata are not fabricated by this single-title adapter. */
  if(u64(g+items+8))return CD(15);
  uint64_t dirs=u64(g+items+16);uint32_t count=u32(g+items+24);
  if(count && !valid(s,dirs,(uint64_t)count*32))return CD(10);
  for(uint32_t i=0;i<count;i++){char b[32];if(!text(g,s,dirs+32ull*i,b,sizeof b)||!component(b))return CD(10);}
  uint64_t param=u64(g+x+(mode==2?80:mode==3?88:mode==4?96:104));
  if(mode>1&&!valid(s,param,mode==4?36:48))return CD(10);
  if(mode==2 && (u32(g+param)>3||u32(g+param+4)>1))return CD(10);
  if(mode==3 && !u32(g+param))return CD(10);
  if(mode==5 && (u32(g+param)!=0||u32(g+param+16)>2))return CD(10);
  uint64_t newitem=u64(g+items+32);if(newitem&&!valid(s,newitem,56))return CD(10);
  free(dialog_metadata);dialog_metadata=NULL;dialog_metadata_size=0;
  dialog_mode=mode;dialog_type=type;dialog_user=user;dialog_new_item=newitem!=0;
  dialog_userdata=u64(g+x+112);dialog_result=1;dialog_button=0;dialog_progress=0;selected[0]=0;
  dialog_status=2;return 0;
 }
 if(EQ("sceSaveDataDialogClose")){if(dialog_status!=2)return CD(11);dialog_result=0;dialog_button=0;dialog_status=3;return 0;}
 if(EQ("sceSaveDataDialogGetResult")){
  if(dialog_status!=3)return CD(5);if(!valid(s,x,72))return CD(13);
  uint64_t dir=u64(g+x+16),param=u64(g+x+24);if(dir&&!valid(s,dir,32))return CD(10);
  if(param&&dialog_metadata&&!valid(s,param,1328))return CD(10);
  if(param&&dialog_metadata&&sd_psf_get(dialog_metadata,dialog_metadata_size,0,g+param,1328,NULL,dialog_metadata_mtime))return CD(14);
  put32(g+x,dialog_mode);put32(g+x+4,dialog_result);put32(g+x+8,dialog_button);
  if(dir){memset(g+dir,0,32);memcpy(g+dir,selected,strlen(selected));}
  memcpy(g+x+32,&dialog_userdata,8);return 0;
 }
 if(EQ("sceSaveDataDialogTerminate")){if(!dialog_status)return CD(3);dialog_status=0;selected[0]=0;free(dialog_metadata);dialog_metadata=NULL;dialog_metadata_size=0;return 0;}
 if(EQ("sceSaveDataDialogProgressBarInc")||EQ("sceSaveDataDialogProgressBarSetValue")){
  if(dialog_status!=2)return CD(11);if(dialog_mode!=5)return CD(15);if(x||a[4]>100)return CD(10);
  if(EQ("sceSaveDataDialogProgressBarSetValue"))dialog_progress=(uint32_t)a[4];
  else {uint64_t value=dialog_progress+a[4];dialog_progress=value>100?100:(uint32_t)value;}return 0;
 }
 return CD(15);
}
static int dispatch(const char*n,const uint64_t*a,uint8_t*g,uint64_t s,uint64_t*r){
 if(!strncmp(n,"sceSaveDataDialog",17)){*r=dialog_call(n,a,g,s);return 1;}
 if(!strncmp(n,"sceSaveData",11)){*r=save_call(n,a,g,s);return 1;}
 /* T1462: FIOS ABI is unaccredited. No FIOS call reaches kernel error
  * translation or the private kernel descriptor table. Keep legacy dispatch. */
 if(!(EQ("sceKernelStat")||EQ("sceKernelOpen")||EQ("sceKernelRead")||EQ("sceKernelWrite")||EQ("sceKernelClose")||EQ("sceKernelLseek")||EQ("sceKernelFsync")))return 0;
 uint64_t x=a[5],y=a[4],z=a[3];int index=-1;
 if(EQ("sceKernelStat")){
  char p[1024];int k=path(g,s,x,p);if(!k)return 0;
  if(!valid(s,y,120)){*r=0x8002000e;return 1;}
  if(k<0){*r=kernel_error();return 1;}*r=stat_call(p,g+y);return 1;
 }
 if(EQ("sceKernelOpen")){
  char p[1024];int k=path(g,s,x,p);if(!k)return 0;if(k<0){*r=kernel_error();return 1;}
  uint32_t flags=(uint32_t)y;
  if((flags&3)==3 || (flags&~(3u|8u|0x200u|0x400u|0x800u))){errno=EINVAL;*r=kernel_error();return 1;}
  int native=(flags&3)==2?O_RDWR:(flags&3)==1?O_WRONLY:O_RDONLY;
  if(flags&0x200)native|=O_CREAT;if(flags&0x400)native|=O_TRUNC;if(flags&8)native|=O_APPEND;if(flags&0x800)native|=O_EXCL;
  if(readonly && (native&(O_WRONLY|O_RDWR|O_CREAT|O_TRUNC))){errno=EACCES;*r=kernel_error();return 1;}
  for(int i=0;i<64;i++)if(!handles[i].used){index=i;break;}if(index<0){*r=0x80020018;return 1;}
  int fd=saved_open(p,native);if(fd<0){*r=kernel_error();return 1;}
  handles[index]=(struct Handle){fd,1,(native&(O_WRONLY|O_RDWR))!=0};*r=HANDLE_BASE+index;return 1;
 }
 if(x<HANDLE_BASE||x>=HANDLE_BASE+64)return 0;index=x-HANDLE_BASE;
 struct Handle *v=&handles[index];if(!v->used){errno=EBADF;*r=kernel_error();return 1;}
 if(EQ("sceKernelClose")){int err=0;if(v->write && fsync(v->fd))err=errno;if(close(v->fd)&&!err)err=errno;v->used=0;errno=err;*r=err?kernel_error():0;return 1;}
 if(EQ("sceKernelRead")||EQ("sceKernelWrite")){
  if(z && !valid(s,y,z)){*r=0x8002000e;return 1;}
  ssize_t t=EQ("sceKernelWrite")?write(v->fd,g+y,z):read(v->fd,g+y,z);
  *r=t<0?kernel_error():(uint64_t)t;return 1;
 }
 if(EQ("sceKernelLseek")){off_t t=lseek(v->fd,(int64_t)y,z);*r=t<0?kernel_error():(uint64_t)t;return 1;}
 if(EQ("sceKernelFsync")){*r=fsync(v->fd)?kernel_error():0;return 1;}
 *r=0x8002002d;return 1;
}

static int is_savedata_or_kernel_io(const char *n) {
 if (!n || n[0] != 's' || n[1] != 'c' || n[2] != 'e') return 0;
 if (!strncmp(n + 3, "SaveData", 8)) return 1;
 if (!strncmp(n + 3, "Kernel", 6)) {
  const char *k = n + 9;
  return !strcmp(k, "Stat") || !strcmp(k, "Open") || !strcmp(k, "Read") || !strcmp(k, "Write") ||
         !strcmp(k, "Close") || !strcmp(k, "Lseek") || !strcmp(k, "Fsync");
 }
 return 0;
}

static uint64_t g_search_seq,g_mount_seq,g_read_seq;

void lift_savedata_activity(uint64_t *search_seq,uint64_t *mount_seq,uint64_t *read_seq){
 if(search_seq)*search_seq=__atomic_load_n(&g_search_seq,__ATOMIC_RELAXED);
 if(mount_seq)*mount_seq=__atomic_load_n(&g_mount_seq,__ATOMIC_RELAXED);
 if(read_seq)*read_seq=__atomic_load_n(&g_read_seq,__ATOMIC_RELAXED);
}

int lift_savedata_hle(const char*n,const uint64_t*a,uint8_t*g,uint64_t s,uint64_t*r){
 if(!is_savedata_or_kernel_io(n)||!a||!g||!r)return 0;
 pthread_mutex_lock(&mutex);int handled=dispatch(n,a,g,s,r);pthread_mutex_unlock(&mutex);
 if(handled){
  if(!strcmp(n,"sceSaveDataDirNameSearch")||!strcmp(n,"sceSaveDataGetParam"))__atomic_fetch_add(&g_search_seq,1,__ATOMIC_RELAXED);
  else if((!strcmp(n,"sceSaveDataMount")||!strcmp(n,"sceSaveDataMount2"))&&*r==0)__atomic_fetch_add(&g_mount_seq,1,__ATOMIC_RELAXED);
  else if(!strcmp(n,"sceKernelOpen")||!strcmp(n,"sceKernelRead"))__atomic_fetch_add(&g_read_seq,1,__ATOMIC_RELAXED);
 }
 return handled;
}
