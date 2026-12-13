/* Synthetic regression tests. No Nintendo dump or console keys required.
 * gcc -std=c11 bootloader/tests/test_compat.c -o test_compat && ./test_compat */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;typedef uint32_t u32;typedef int32_t s32;
typedef struct{u32 offset,size_decomp,size_comp,attribute;}section;
typedef struct{u32 magic;u8 name[12];uint64_t tid;u32 version;u8 priority,cpu,reserved,flags;section sections[6];u32 caps[32];u8 data[];}pkg2_kip1_t;
typedef struct info{pkg2_kip1_t *kip1;u32 size;struct info *next;}pkg2_kip1_info_t;
typedef struct{pkg2_kip1_info_t *first;}link_t;
#define LIST_FOREACH_ENTRY(type,name,list,member) for(type *name=(list)->first;name;name=name->next)
static char status[512];static u8 *test_module;static u32 test_module_size;
static int f_mkdir(const char *p){(void)p;return 0;}
static int f_unlink(const char *p){(void)p;status[0]=0;return 0;}
static int sd_save_to_file(const void *p,u32 n,const char *file){(void)file;assert(n<sizeof(status));memcpy(status,p,n);status[n]=0;return 0;}
static void gfx_printf(const char *p,...){(void)p;}
static void *sd_file_read(const char *p,u32 *n){(void)p;if(!test_module)return NULL;*n=test_module_size;void *copy=malloc(*n);memcpy(copy,test_module,*n);return copy;}
static int se_sha_hash_256_oneshot(void *,const void *,u32);
static u32 _pkg2_calc_kip1_size(pkg2_kip1_t *p){u32 n=sizeof(*p);for(int i=0;i<6;i++)n+=p->sections[i].size_comp;return n;}
static int _kipm_inject(const char *path,char *name,pkg2_kip1_info_t *ki){(void)path;(void)name;(void)ki;return 0;}
#include "../compat/usbcart_compat.inl"
/* Stub cryptographic identities only for marked synthetic fixtures. Production
 * hekate uses the hardware SHA-256 implementation and the complete allowlist. */
static int se_sha_hash_256_oneshot(void *out,const void *bytes,u32 size){
 memset(out,0,32);
 if(size==USBCART_EMUMMC_SIZE+128){if(((const u8*)bytes)[size-1]==0x44)memcpy(out,usbcart_emummc_hash,32);return 0;}
 const pkg2_kip1_t *kip=bytes;
 if(kip->version==1)memcpy(out,usbcart_plain_fs_hash,32);
 if(kip->version==2)memcpy(out,usbcart_kip_hash,32);
 if(kip->version==5)memcpy(out,usbcart_stock_fs_id,8);
 return 0;
}
int main(void){
 pkg2_kip1_t *stock=calloc(1,256),*custom=calloc(1,USBCART_KIP_SIZE);
 assert(stock&&custom);stock->tid=custom->tid=0x0100000000000000ULL;
 memcpy(stock->name,"FS",3);memcpy(custom->name,"FS",3);stock->version=1;custom->version=2;
 custom->sections[0].size_comp=USBCART_KIP_SIZE-256;
 pkg2_kip1_info_t ki={stock,256,NULL};link_t info={&ki};
 pkg2_usbcart_begin(true);assert(pkg2_usbcart_prepare(&info,custom)==1&&usbcart_active);
 assert(*(u32*)custom->data==0); /* SYS preparation does not inject a module. */
 pkg2_usbcart_begin(true);stock->version=3;
 assert(pkg2_usbcart_prepare(&info,custom)==0&&!usbcart_active);assert(!strncmp(status,"UNSUPPORTED:",12));
 assert(ki.kip1==stock); /* Fallback retains the selected NAND's original FS. */
 pkg2_usbcart_begin(false);assert(!strncmp(status,"DISABLED:",9)&&!usbcart_active);
 stock->version=5;assert(pkg2_usbcart_prepare(&info,custom)==1&&usbcart_active);
 pkg2_usbcart_begin(true);
 stock->version=1;custom->version=3;assert(pkg2_usbcart_prepare(&info,custom)==-1);
 custom->version=2;pkg2_usbcart_begin(true);assert(pkg2_usbcart_prepare(&info,custom)==1);
 *(u32*)custom->data=0xd10443ff;
 *(u32*)(custom->data+USBCART_FS_BASE)=usbcart_branch(USBCART_FS_BASE,USBCART_FS_BASE+0x80);
 *(u32*)(custom->data+USBCART_ENTRY_BRANCH)=usbcart_branch(USBCART_ENTRY_BRANCH,USBCART_FS_BASE);
 test_module_size=USBCART_EMUMMC_SIZE+128;test_module=malloc(test_module_size);assert(test_module);memset(test_module,0x44,test_module_size);
 test_module[test_module_size-1]=0x45;assert(usbcart_inject_official_emummc(&(pkg2_kip1_info_t){custom,USBCART_KIP_SIZE,NULL})==1);
 test_module[test_module_size-1]=0x44;assert(usbcart_inject_official_emummc(&(pkg2_kip1_info_t){custom,USBCART_KIP_SIZE,NULL})==0);
 assert(!memcmp(custom->data+USBCART_PREFIX_SIZE,test_module+128,USBCART_EMUMMC_SIZE));
 assert(!memcmp(custom->caps,test_module,128));
 assert(*(u32*)(custom->data+USBCART_ENTRY_BRANCH)==usbcart_branch(USBCART_ENTRY_BRANCH,USBCART_FS_BASE+0x80));
 free(test_module);free(custom);free(stock);puts("PASS: opt-in reset, unsupported firmware fallback, unchanged original FS, invalid KIP/module rejection, official module copy, startup branch targets.");
}
