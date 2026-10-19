/* Execute the production frontend with ownership-checking TEE/SCM doubles. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/elf.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uintptr_t phys_addr_t;
#define __init
#define __exit
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define module_init(...)
#define module_exit(...)
#define MODULE_LICENSE(...)
#define MODULE_DESCRIPTION(...)
#define THIS_MODULE ((void *)1)
#define GFP_KERNEL 0
#define PAGE_SIZE 4096UL
#define SZ_1M (1024UL * 1024)
#define SZ_4M (4 * SZ_1M)
#define SZ_16M (16 * SZ_1M)
#define U32_MAX UINT32_MAX
#define ALIGN(n,a) (((n) + (a)-1) & ~((a)-1))
#define PAGE_ALIGN(n) ALIGN(n, PAGE_SIZE)
#define IS_ALIGNED(n,a) (!((n) & ((a)-1)))
#define QCOM_TZMEM_POLICY_STATIC 1
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define check_add_overflow __builtin_add_overflow
#define WRITE_ONCE(v,x) ((v)=(x))
#define READ_ONCE(v) (v)
static char error_log[8192];
static void capture_error(const char *fmt, ...) {
 size_t used = strlen(error_log);
 va_list args;
 va_start(args, fmt);
 int n = vsnprintf(error_log + used, sizeof(error_log) - used, fmt, args);
 va_end(args);
 assert(n >= 0 && (size_t)n < sizeof(error_log) - used);
}
#define dev_err(dev,...) capture_error(__VA_ARGS__)
#define dev_warn(...) ((void)0)
#define container_of(p,t,m) ((t *)((char *)(p) - offsetof(t,m)))
#define secs_to_jiffies(x) (x)
#define ERESTARTSYS 512
struct device { int unused; };
struct mutex { bool held; };
static void mutex_init(struct mutex *m) { m->held = false; }
static void mutex_lock(struct mutex *m) { assert(!m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { assert(m->held); m->held = false; }
#define lockdep_assert_held(m) assert((m)->held)
typedef int atomic_t;
static int atomic_xchg(atomic_t *v, int n) { int old = *v; *v = n; return old; }
#define atomic_read(v) (*(v))
typedef int wait_queue_head_t;
#define init_waitqueue_head(w) (*(w)=0)
#define wake_up(w) ((void)(w))
#define wake_up_interruptible(w) ((void)(w))
static long fake_wait(void);
#define wait_event_timeout(w,condition,t) (fake_wait() && (condition) ? 1 : 0)
#define wait_event_interruptible(w,condition) ((condition) ? 0 : -ERESTARTSYS)
struct list_head { struct list_head *next, *prev; };
static void INIT_LIST_HEAD(struct list_head *h) { h->next=h; h->prev=h; }
static void list_add_tail(struct list_head *n, struct list_head *h) {
 n->prev=h->prev; n->next=h; h->prev->next=n; h->prev=n;
}
static void list_del(struct list_head *n) { n->prev->next=n->next; n->next->prev=n->prev; }
static bool list_empty(struct list_head *h) { return h->next==h; }
#define list_for_each_entry(p,h,m) \
 for (p=container_of((h)->next,__typeof__(*p),m); &(p)->m!=(h); p=container_of((p)->m.next,__typeof__(*p),m))
#define list_for_each_entry_safe(p,n,h,m) \
 for (p=container_of((h)->next,__typeof__(*p),m), n=container_of((p)->m.next,__typeof__(*p),m); \
      &(p)->m!=(h); p=n,n=container_of((n)->m.next,__typeof__(*n),m))
static int fail_alloc, allocations, pins;
#define kzalloc_obj(p) kzalloc(sizeof(p), GFP_KERNEL)
static void *kzalloc(size_t size, int flags) {
 (void)flags;
 if (fail_alloc && !--fail_alloc) return NULL;
 void *p=calloc(1,size); assert(p); allocations++; return p;
}
static void kfree(void *p) { if (p) { allocations--; free(p); } }
static void memzero_explicit(void *p, size_t n) { memset(p,0,n); }
static void __module_get(void *module) { assert(module==THIS_MODULE); pins++; }
static void strscpy(char *out, const char *in, size_t n) { assert(strlen(in)<n); strcpy(out,in); }
static void *memchr_inv(const void *p, int v, size_t n) {
 const u8 *b=p; for(size_t i=0;i<n;i++) if(b[i]!=v) return (void *)(b+i); return NULL;
}
static u16 get_unaligned_le16(const void *p) { u16 v; memcpy(&v,p,2); return v; }
static u64 get_unaligned_le64(const void *p) { u64 v; memcpy(&v,p,8); return v; }
static u32 get_unaligned_le32(const void *p) { u32 v; memcpy(&v,p,4); return v; }
struct firmware { size_t size; const u8 *data; };
static struct firmware fixture, segments[100];
static int firmware_refs, firmware_error, segment_calls;
static int request_firmware(const struct firmware **fw, const char *name, struct device *dev) {
 (void)dev;
 if (firmware_error) return firmware_error;
 const char *dot=strrchr(name,'.'); assert(dot);
 if (!strcmp(dot,".mdt")) *fw=&fixture;
 else { unsigned i; assert(sscanf(dot,".b%u",&i)==1 && i<100); *fw=&segments[i]; segment_calls++; }
 firmware_refs++; return 0;
}
static void release_firmware(const struct firmware *fw) { assert(fw && firmware_refs>0); firmware_refs--; }
struct qcom_tzmem_pool_config { unsigned policy; size_t initial_size,max_size; };
struct qcom_tzmem_pool { void *data; size_t size; struct qcom_tzmem_pool *next; };
static struct qcom_tzmem_pool *pools;
static int live_pools, live_tz;
static bool reject_new_pools;
static struct qcom_tzmem_pool *qcom_tzmem_pool_new(const struct qcom_tzmem_pool_config *cfg) {
 assert(cfg->policy==1 && cfg->initial_size==cfg->max_size);
 if (reject_new_pools) return ERR_PTR(-ENOMEM);
 struct qcom_tzmem_pool *p=kzalloc(sizeof(*p),0); if(!p) return ERR_PTR(-ENOMEM);
 p->size=cfg->initial_size; p->next=pools; pools=p; live_pools++; return p;
}
static void *qcom_tzmem_alloc(struct qcom_tzmem_pool *p, size_t size, int flags) {
 assert(p && !p->data && size==p->size);
 p->data=kzalloc(size,flags); if(p->data) live_tz++; return p->data;
}
static phys_addr_t qcom_tzmem_to_phys(void *va) {
 for(struct qcom_tzmem_pool *p=pools;p;p=p->next) {
  uintptr_t off=(uintptr_t)va-(uintptr_t)p->data;
  if(p->data && off<p->size) return 0x10001000UL+off;
 }
 return 0;
}
static void qcom_tzmem_free(void *data) {
 for(struct qcom_tzmem_pool *p=pools;p;p=p->next) if(p->data==data) {
  kfree(data); p->data=NULL; live_tz--; return;
 }
 assert(false);
}
static void qcom_tzmem_pool_free(struct qcom_tzmem_pool *p) {
 assert(!p->data);
 struct qcom_tzmem_pool **slot=&pools; while(*slot!=p) { assert(*slot);slot=&(*slot)->next; }
 *slot=p->next; live_pools--; kfree(p);
}
#define TEE_SHM_POOL 1
#define TEE_SHM_DYNAMIC 2
#define TEE_DESC_PRIVILEGED 1
#define TEE_IOCTL_UUID_LEN 16
#define TEE_IOCTL_PARAM_ATTR_TYPE_NONE 0
#define TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT 1
#define TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_OUTPUT 2
#define TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT 5
#define TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT 6
#define TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT 7
struct tee_context;
struct tee_device;
struct tee_shm_pool;
struct tee_shm { int id,refs; unsigned flags; size_t size; void *va; struct tee_context *ctx; };
struct tee_param { u64 attr; union { struct {u64 a,b,c;} value; struct {struct tee_shm *shm;size_t shm_offs,size;} memref; } u; };
struct tee_context { struct tee_device *teedev; void *data; };
struct tee_ioctl_open_session_arg { u8 uuid[16]; u32 num_params,session,ret,ret_origin; };
struct tee_ioctl_invoke_arg { u32 func,num_params,session,ret,ret_origin; };
struct tee_ioctl_version_data { u32 impl_id,impl_caps,gen_caps; };
struct tee_shm_pool_ops {
 int (*alloc)(struct tee_shm_pool *,struct tee_shm *,size_t,size_t);
 void (*free)(struct tee_shm_pool *,struct tee_shm *);
 void (*destroy_pool)(struct tee_shm_pool *);
};
struct tee_shm_pool { const struct tee_shm_pool_ops *ops; };
struct tee_driver_ops {
 void (*get_version)(struct tee_device *,struct tee_ioctl_version_data *);
 int (*open)(struct tee_context *);
 void (*close_context)(struct tee_context *);
 void (*release)(struct tee_context *);
 int (*open_session)(struct tee_context *,struct tee_ioctl_open_session_arg *,struct tee_param *);
 int (*close_session)(struct tee_context *,u32);
 int (*invoke_func)(struct tee_context *,struct tee_ioctl_invoke_arg *,struct tee_param *);
 int (*supp_recv)(struct tee_context *,u32 *,u32 *,struct tee_param *);
 int (*supp_send)(struct tee_context *,u32,u32,struct tee_param *);
};
struct tee_desc { const char *name; const struct tee_driver_ops *ops; void *owner; int flags; };
struct tee_device { void *data; const struct tee_desc *desc; };
static struct tee_shm *shms[16];
static int shm_get_error, shm_puts;
static size_t tee_shm_get_size(struct tee_shm *s) { return s->size; }
static int tee_shm_get_id(struct tee_shm *s) { return s->id; }
static void *tee_shm_get_va(struct tee_shm *s, size_t off) { return off<s->size ? s->va+off : ERR_PTR(-EINVAL); }
static struct tee_shm *tee_shm_get_from_id(struct tee_context *ctx,int id) {
 if(shm_get_error) return ERR_PTR(shm_get_error);
 if(id<0 || id>=16 || !shms[id] || shms[id]->ctx!=ctx) return ERR_PTR(-EINVAL);
 shms[id]->refs++; return shms[id];
}
static void tee_shm_put(struct tee_shm *s) { assert(s && !IS_ERR(s) && s->refs>0); s->refs--; shm_puts++; }
static bool tee_param_is_memref(struct tee_param *p) { return p->attr>=5 && p->attr<=7; }
static int tee_dyn_shm_alloc_helper(struct tee_shm *s,size_t size,size_t align,void *cb) {
 (void)align;(void)cb;s->va=kzalloc(size,0); s->size=size; return s->va ? 0 : -ENOMEM;
}
static void tee_dyn_shm_free_helper(struct tee_shm *s,void *cb) { (void)cb; kfree(s->va); }
static void tee_shm_pool_free(struct tee_shm_pool *p) { kfree(p); }
static void *tee_get_drvdata(struct tee_device *dev) { return dev->data; }
static struct tee_device *tee_device_alloc(const struct tee_desc *desc,struct device *dev,struct tee_shm_pool *pool,void *data) {
 (void)dev;(void)pool;struct tee_device *d=kzalloc(sizeof(*d),0);if(!d)return ERR_PTR(-ENOMEM);d->data=data;d->desc=desc;return d;
}
static int tee_device_register(struct tee_device *dev) { (void)dev;return 0; }
static void tee_device_unregister(struct tee_device *dev) { kfree(dev); }
static struct device *root_device_register(const char *name) { (void)name;void *p=kzalloc(sizeof(struct device),0);return p?p:ERR_PTR(-ENOMEM); }
static void root_device_unregister(struct device *dev) { kfree(dev); }
#define CAP_SYS_ADMIN 1
static bool admin=true;
static bool capable(int cap) { assert(cap==CAP_SYS_ADMIN);return admin; }
/* LIFECYCLE_HEADER */
static int register_error, unregister_error, load_error, send_error, shutdown_error;
static unsigned register_calls, unregister_calls, load_calls, send_calls, shutdown_calls;
static enum qcom_scm_qseecom_completion registration, withdrawal, loading, sending, shutdown_completion;
static struct qcom_scm_qseecom_listener *registered;
static struct qcom_scm_qseecom_listener *registry[16];
static bool load_callback;
static int lookup_error;
static unsigned lookup_calls;
static u32 resident_id;
static bool diagnostic_fault;
static void fault_outcome(struct qcom_scm_qseecom_outcome *o) {
 if (!diagnostic_fault) return;
 o->transport_status = -EIO;
 o->listener_status = -ETIMEDOUT;
 o->result = 2;
 o->response_type = 0xee01;
 /* These opaque fields must never enter the diagnostic log. */
 o->data = 0xdecafbad12345678ULL;
 o->app_id = 0xdeadbeef;
}
static int qcom_scm_qseecom_app_get_id(const char *name, u32 *id)
{
	assert(!strcmp(name, "keymaster") || !strcmp(name, "keymaster64"));
	lookup_calls++;
	*id = resident_id;
	return lookup_error;
}
static int qcom_scm_qseecom_listener_register_checked(struct qcom_scm_qseecom_listener *l,struct qcom_scm_qseecom_outcome *o) {
 register_calls++;fault_outcome(o);o->completion=registration;
 for(unsigned i=0;i<16;i++) if(registry[i] && registry[i]->id==l->id) {o->completion=QCOM_QSEECOM_NOT_SUBMITTED;return -EEXIST;}
 if(!register_error || registration==QCOM_QSEECOM_UNRESOLVED) {
  unsigned i=0;while(i<16 && registry[i])i++;assert(i<16);registry[i]=l;registered=l;pins++;
 }
 return register_error;
}
static int qcom_scm_qseecom_listener_unregister_checked(struct qcom_scm_qseecom_listener *l,struct qcom_scm_qseecom_outcome *o) {
 unregister_calls++;fault_outcome(o);unsigned i=0;while(i<16 && registry[i]!=l)i++;assert(i<16);o->completion=withdrawal;
 if(!unregister_error) {registry[i]=NULL;registered=NULL;for(i=0;i<16;i++)if(registry[i])registered=registry[i];pins--;}
 return unregister_error;
}
static int qcom_scm_qseecom_app_load_checked(void *data,size_t mdt,size_t image,struct qcom_scm_qseecom_outcome *o) {
 load_calls++;assert(IS_ALIGNED(qcom_tzmem_to_phys(data),SZ_4M));
 assert(mdt==fixture.size && image>=mdt);
 assert(!memchr_inv(data+image,0,mdt));
 if(load_callback) {assert(registered && !registered->service(registered));}
 fault_outcome(o);o->completion=loading;o->app_id=load_error?0:42;return load_error;
}
static int qcom_scm_qseecom_app_shutdown_checked(u32 id,struct qcom_scm_qseecom_outcome *o) {
 shutdown_calls++;fault_outcome(o);assert(id==42);o->completion=shutdown_completion;return shutdown_error;
}
static int qcom_scm_qseecom_app_send_mod32_checked(
	u32 id, void *req, size_t rs, void *rsp, size_t ss, void *wl,
	const struct qcom_scm_qseecom_ref32 *refs, unsigned int nr,
	struct qcom_scm_qseecom_outcome *o)
{
	send_calls++;
	assert((id == 42 || id == resident_id) && rs && ss && wl);
	assert(get_unaligned_le32(req) == 0x12345678);
	if (req != rsp)
		assert(!memchr_inv(rsp, 0, ss));
	for (unsigned i = 0; i < nr; i++) {
		assert(refs[i].size && refs[i].buffer);
		memset(refs[i].buffer, 0x33, refs[i].size);
	}
	memset(rsp, 0x22, ss);
	((u8 *)req)[28] = 0x44;
	fault_outcome(o);
	o->completion = sending;
	return send_error;
}
/* IMAGE_SOURCE */
/* CORE_SOURCE */

static struct tee_context ctx, client;
static struct tee_shm shared,name_shm,command_shm;
static u8 shared_data[PAGE_SIZE],name_data[QSEE_MAX_NAME],command_data[PAGE_SIZE],firmware_data[128];
static int wait_mode;
static long fake_wait(void) {
 if (!wait_mode) return 0;
 u32 fn=0,num=2;struct tee_param p[2]={};
 assert(!qsee_recv(&ctx,&fn,&num,p));assert(fn==10 && num==2);
 assert(p[1].u.memref.shm==&shared && p[0].u.value.a==qsee->cookie);
 struct tee_param answer={.attr=TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_OUTPUT,.u.value.a=p[0].u.value.a};
 if(wait_mode==2) { answer.u.value.a--;assert(qsee_send(&ctx,0,1,&answer)==-ESTALE);return 0; }
 memset(shared_data,0x5a,sizeof(shared_data));
 assert(!qsee_send(&ctx,wait_mode==3,1,&answer));
 assert(qsee_send(&ctx,0,1,&answer)==-ESTALE); /* duplicate cannot overwrite */
 return 1;
}
static struct tee_param memref(struct tee_shm *s, u32 attr,size_t off,size_t size) {
 return (struct tee_param){.attr=attr,.u.memref={.shm=s,.shm_offs=off,.size=size}};
}
static void setup(void) {
 error_log[0]=0;diagnostic_fault=false;
 allow_keymaster=false;lookup_error=0;lookup_calls=0;resident_id=9;
 assert(!allocations && !live_pools && !live_tz && !firmware_refs);
 register_error=unregister_error=load_error=send_error=shutdown_error=0;
 register_calls=unregister_calls=load_calls=send_calls=shutdown_calls=0;
 registration=withdrawal=loading=sending=shutdown_completion=QCOM_QSEECOM_COMPLETED;
 registered=NULL;memset(registry,0,sizeof(registry));load_callback=false;recovery_required=false;pins=0;fail_alloc=0;shm_get_error=0;shm_puts=0;firmware_error=0;wait_mode=0;segment_calls=0;
 assert(!qsee_init());ctx=(struct tee_context){.teedev=qsee->priv};client=(struct tee_context){.teedev=qsee->client};
 assert(!qsee_open(&ctx));assert(!qsee_open(&client));
 shared=(struct tee_shm){.id=1,.refs=1,.flags=TEE_SHM_POOL,.size=PAGE_SIZE,.va=shared_data,.ctx=&ctx};shms[1]=&shared;
 name_shm=(struct tee_shm){.id=2,.refs=1,.flags=TEE_SHM_POOL,.size=QSEE_MAX_NAME,.va=name_data,.ctx=&ctx};shms[2]=&name_shm;
 command_shm=(struct tee_shm){.id=3,.refs=1,.flags=TEE_SHM_POOL,.size=PAGE_SIZE,.va=command_data,.ctx=&client};shms[3]=&command_shm;
 memset(firmware_data,0,sizeof(firmware_data));
 Elf32_Ehdr *e=(void *)firmware_data;memcpy(e->e_ident,ELFMAG,SELFMAG);e->e_ident[EI_CLASS]=ELFCLASS32;e->e_ident[EI_DATA]=ELFDATA2LSB;e->e_ident[EI_VERSION]=EV_CURRENT;
 e->e_phoff=sizeof(*e);e->e_phnum=1;e->e_phentsize=sizeof(Elf32_Phdr);
 fixture=(struct firmware){.data=firmware_data,.size=sizeof(firmware_data)};
 memset(name_data,0,sizeof(name_data));strcpy((char *)name_data,"gfp9608");
}
static int open_listener(void) {
 struct tee_ioctl_open_session_arg a={.num_params=2};
 struct tee_param p[2]={{.attr=TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT,.u.value.a=10},memref(&shared,7,0,PAGE_SIZE)};
 int ret=qsee_open_session(&ctx,&a,p);return ret?ret:(int)a.session;
}
static int open_app(struct tee_context *c) {
 struct tee_ioctl_open_session_arg a={.num_params=1};struct tee_param p=memref(&name_shm,5,0,strnlen((char *)name_data,sizeof(name_data)-1)+1);
 int ret=qsee_open_session(c,&a,&p);return ret?ret:(int)a.session;
}
static int invoke_app(u32 id,u64 width) {
 u32 magic=0x12345678;memcpy(command_data,&magic,4);
 struct tee_ioctl_invoke_arg a={.num_params=4,.session=id};
 struct tee_param p[4]={memref(&command_shm,5,0,64),memref(&command_shm,6,64,64),{.attr=1,.u.value={.a=4,.b=width}},memref(&command_shm,7,128,256)};
 return qsee_invoke(&client,&a,p);
}
static int invoke_aliased(u32 id)
{
	u32 magic = 0x12345678;
	memcpy(command_data, &magic, 4);
	struct tee_ioctl_invoke_arg a = { .num_params = 4, .session = id };
	struct tee_param p[4] = { memref(&command_shm, 5, 0, 64),
				  memref(&command_shm, 6, 0, 64),
				  { .attr = 1, .u.value = { .a = 4, .b = 4 } },
				  memref(&command_shm, 7, 128, 256) };
	return qsee_invoke(&client, &a, p);
}
static void teardown(void) {
 qsee_close_context(&ctx);qsee_close_context(&client);
 /* Model reboot for resources deliberately quarantined. Never production cleanup. */
 struct qsee_listener *l,*ln;
 list_for_each_entry_safe(l,ln,&qsee->retained_listeners,node) {
  list_del(&l->node);qsee_buffer_finish(qsee,l->buffer,QCOM_QSEECOM_COMPLETED);qsee_listener_free(l);
 }
 struct qsee_buffer *b,*bn;
 list_for_each_entry_safe(b,bn,&qsee->retained_buffers,node) {list_del(&b->node);qsee_buffer_finish(qsee,b,QCOM_QSEECOM_COMPLETED);}
 struct qsee_app *a,*an;
 list_for_each_entry_safe(a,an,&qsee->apps,node) {list_del(&a->node);kfree(a);}
 qsee_release(&ctx);qsee_release(&client);qsee_exit();
 assert(shared.refs==1 && name_shm.refs==1 && command_shm.refs==1);
 assert(!allocations && !live_pools && !live_tz && !firmware_refs);
}
static unsigned cases;
#define CHECK(x) do { assert(x); cases++; } while(0)
static void check_diagnostic(const char *stage, bool retained)
{
 char expected[1024];
 snprintf(expected, sizeof(expected),
          "operation=%s error=-117 completion=2 transport=-5 listener=-110 result=0x2 response_type=0xee01\n%s",
          stage, retained ? "uncertain ownership; retaining resources until reboot\n" : "");
 /* An exact allowlist also rejects payloads, names, app IDs and addresses. */
 CHECK(!strcmp(error_log, expected));
}
static void diagnostic_tests(void)
{
 setup();
 int loader = open_app(&ctx), consumer = open_app(&client);
 CHECK(loader > 0 && consumer > 0 && !invoke_app(consumer, 4));
 CHECK(!qsee_close_session(&client, consumer));
 CHECK(!qsee_close_session(&ctx, loader));
 int listener = open_listener();
 CHECK(listener > 0 && !qsee_close_session(&ctx, listener));
 CHECK(!error_log[0]);
 teardown();

 setup();diagnostic_fault=true;load_error=-EUCLEAN;loading=QCOM_QSEECOM_UNRESOLVED;
 CHECK(open_app(&ctx)==-EUCLEAN && live_tz==1 && pins==1);
 check_diagnostic("app-load", true);teardown();

 setup();CHECK(open_app(&ctx)>0);consumer=open_app(&client);CHECK(consumer>0);
 diagnostic_fault=true;send_error=-EUCLEAN;sending=QCOM_QSEECOM_UNRESOLVED;
 CHECK(invoke_app(consumer,4)==-EUCLEAN && live_tz==1 && pins==1);
 check_diagnostic("app-send", true);teardown();

 setup();loader=open_app(&ctx);CHECK(loader>0);
 diagnostic_fault=true;shutdown_error=-EUCLEAN;shutdown_completion=QCOM_QSEECOM_UNRESOLVED;
 CHECK(!qsee_close_session(&ctx,loader) && pins==1 && !list_empty(&qsee->apps));
 check_diagnostic("app-shutdown", true);teardown();

 setup();diagnostic_fault=true;register_error=-EUCLEAN;registration=QCOM_QSEECOM_UNRESOLVED;
 CHECK(open_listener()==-EUCLEAN && pins==2 && live_tz==1 && shared.refs==2);
 check_diagnostic("listener-register", true);teardown();

 setup();listener=open_listener();CHECK(listener>0);
 diagnostic_fault=true;unregister_error=-EUCLEAN;withdrawal=QCOM_QSEECOM_UNRESOLVED;
 CHECK(!qsee_close_session(&ctx,listener) && pins==2 && live_tz==1 && shared.refs==2);
 check_diagnostic("listener-unregister", true);teardown();

 setup();fail_alloc=4; /* Staging pool allocation, before any SCM submission. */
 CHECK(open_app(&ctx)==-ENOMEM && !load_calls && !live_tz && !pins);
 CHECK(!strcmp(error_log, "operation=app-load-alloc error=-12 completion=0 transport=0 listener=0 result=0x0 response_type=0x0\n"));
 CHECK(!recovery_required && open_app(&ctx)>0);teardown();
}
static void staging_pressure_test(void)
{
 load_buffer_size=SZ_16M;
 setup();
 /* Memory is available at module startup, but contiguous allocations fail
  * once desktop/Android workloads have fragmented the DMA region. */
 reject_new_pools=true;
 int loader=open_app(&ctx);
 CHECK(loader>0);
 CHECK(qsee->load_buffer && !memchr_inv(qsee->load_buffer->data,0,qsee->load_buffer->size));
 CHECK(!qsee_close_session(&ctx,loader));
 loader=open_app(&ctx);
 CHECK(loader>0 && load_calls==2);
 CHECK(!qsee_close_session(&ctx,loader));
 reject_new_pools=false;
 teardown();

 setup();
 load_error=-EIO;
 CHECK(open_app(&ctx)==-EIO && !recovery_required && live_tz==1);
 CHECK(!memchr_inv(qsee->load_buffer->data,0,qsee->load_buffer->size));
 load_error=0;reject_new_pools=true;
 CHECK(open_app(&ctx)>0);
 reject_new_pools=false;
 teardown();

 setup();
 struct qsee_buffer *reserved=qsee->load_buffer;
 load_error=-EUCLEAN;loading=QCOM_QSEECOM_UNRESOLVED;
 CHECK(open_app(&ctx)==-EUCLEAN && recovery_required && pins==1);
 CHECK(!qsee->load_buffer && !list_empty(&qsee->retained_buffers));
 CHECK(memchr_inv(reserved->data,0,reserved->size));
 CHECK(open_app(&ctx)==-EHOSTDOWN && load_calls==1);
 teardown();

 /* A larger image uses independent staging; it cannot overrun the reserve. */
 load_buffer_size=PAGE_SIZE;
 setup();
 CHECK(open_app(&ctx)>0 && live_tz==1);
 teardown();

 load_buffer_size=SZ_16M;
 for (int fail=1;fail<=8;fail++) {
  fail_alloc=fail;
  CHECK(qsee_init()==-ENOMEM);
  CHECK(!allocations && !live_tz && !live_pools);
 }
 fail_alloc=0;
 load_buffer_size=2*QSEE_MAX_IMAGE+SZ_4M+1;
 CHECK(qsee_init()==-EINVAL && !allocations);
 load_buffer_size=0;
}
static void listener_tests(void) {
 setup();int id=open_listener();CHECK(id>0 && shared.refs==2 && pins==1 && register_calls==1);
 wait_mode=1;CHECK(!registered->service(registered));CHECK(shared_data[0]==0x5a && ((u8 *)registered->buffer)[0]==0x5a);
 CHECK(!qsee_close_session(&ctx,id));CHECK(!registered && !pins && !live_tz && shared.refs==2);
 /* Successful withdrawal retains output memref lifetime until context close. */
 qsee_close_context(&ctx);CHECK(shared.refs==1);teardown();
 setup();CHECK(open_listener()>0);CHECK(open_listener()==-EEXIST && shared.refs==2 && live_tz==1 && pins==1);teardown();
 setup();CHECK(open_listener()>0);
 struct tee_ioctl_open_session_arg second={.num_params=2};
 struct tee_param second_p[2]={{.attr=1,.u.value.a=0x7000},memref(&shared,7,0,PAGE_SIZE)};
 CHECK(!qsee_open_session(&ctx,&second,second_p) && shared.refs==3 && pins==2);
 CHECK(!qsee_close_session(&ctx,second.session) && pins==1 && shared.refs==3);
 teardown();
 setup();shm_get_error=-ENOENT;CHECK(open_listener()==-ENOENT && !register_calls && shared.refs==1);teardown();
 for(int fail=1;fail<=5;fail++) {setup();fail_alloc=fail;CHECK(open_listener()==-ENOMEM);CHECK(!register_calls && shared.refs==1 && !live_pools);teardown();}
 setup();register_error=-EIO;CHECK(open_listener()==-EIO && !pins && !live_tz && shared.refs==1);teardown();
 setup();register_error=-EUCLEAN;registration=QCOM_QSEECOM_UNRESOLVED;
 CHECK(open_listener()==-EUCLEAN && registered && pins==2 && live_tz==1 && shared.refs==2);
 CHECK(open_listener()==-EHOSTDOWN);teardown();
 for(int state=0;state<3;state++) {setup();id=open_listener();unregister_error=-EIO;withdrawal=state;
 CHECK(!qsee_close_session(&ctx,id));CHECK(registered && pins==2 && live_tz==1 && shared.refs==2);
 CHECK(registered->service(registered)==-EHOSTDOWN);teardown();}
 setup();CHECK(open_listener()>0);wait_mode=0;CHECK(registered->service(registered)==-ETIMEDOUT);
 memset(shared_data,0x66,sizeof(shared_data));wait_mode=1;CHECK(registered->service(registered)==-EHOSTDOWN);
 CHECK(shared_data[0]==0x66);
 CHECK(!qsee_close_session(&ctx,1));CHECK(open_listener()==-EHOSTDOWN);
 CHECK(register_calls==1);teardown();
 setup();CHECK(open_listener()>0);wait_mode=2;CHECK(registered->service(registered)==-ETIMEDOUT);teardown();
 setup();CHECK(open_listener()>0);memset(registered->buffer,0x11,PAGE_SIZE);wait_mode=3;
 CHECK(registered->service(registered)==-EIO);CHECK(((u8 *)registered->buffer)[0]==0x11);teardown();
 setup();CHECK(open_listener()>0);qsee->cookie=U32_MAX;CHECK(registered->service(registered)==-EHOSTDOWN);teardown();
 setup();struct tee_param p[3]={memref(&shared,7,0,10),memref(&shared,7,0,10),memref(&shared,7,0,10)};
 shared.refs+=3;u32 fn=0,num=3;CHECK(qsee_recv(&ctx,&fn,&num,p)==-EINVAL && shared.refs==1);
 num=1;shared.refs++;CHECK(qsee_recv(&ctx,&fn,&num,p)==-EINVAL && shared.refs==1);teardown();
 setup();CHECK(open_listener()>0);struct tee_param empty[2]={};num=2;
 CHECK(qsee_recv(&client,&fn,&num,empty)==-EPERM);teardown();
}
static void app_tests(void) {
 setup();CHECK(open_listener()>0);load_callback=true;wait_mode=1;
 CHECK(open_app(&ctx)>0 && qsee->cookie==1 && ((u8 *)registered->buffer)[0]==0x5a);
 teardown();
 setup();CHECK(open_app(&client)==-ENOENT && !load_calls);int loader=open_app(&ctx);CHECK(loader>0 && load_calls==1 && !live_tz);
 int consumer=open_app(&client);CHECK(consumer>0 && load_calls==1);
 CHECK(!qsee_close_session(&ctx,loader) && !shutdown_calls);
 CHECK(invoke_app(consumer,8)==-EINVAL && !send_calls);
 CHECK(!invoke_app(consumer,4) && command_data[64]==0x22 && command_data[128]==0x33);
 CHECK(!invoke_aliased(consumer) && command_data[28]==0x44 && command_data[128]==0x33);
 CHECK(!qsee_close_session(&client,consumer) && shutdown_calls==1 && list_empty(&qsee->apps));teardown();
 for(int state=0;state<3;state++) {setup();load_error=-EIO;loading=state;CHECK(open_app(&ctx)==-EIO);
 CHECK(live_tz==(state==QCOM_QSEECOM_UNRESOLVED));CHECK(pins==(state==QCOM_QSEECOM_UNRESOLVED));teardown();}
 setup();loader=open_app(&ctx);consumer=open_app(&client);CHECK(loader>0 && consumer>0);
 send_error=-EUCLEAN;sending=QCOM_QSEECOM_UNRESOLVED;CHECK(invoke_app(consumer,4)==-EUCLEAN && live_tz==1 && pins==1);
 CHECK(!qsee_close_session(&ctx,loader));CHECK(!qsee_close_session(&client,consumer));CHECK(!shutdown_calls && !list_empty(&qsee->apps));teardown();
 for(int state=0;state<3;state++) {setup();loader=open_app(&ctx);shutdown_error=-EIO;shutdown_completion=state;
 CHECK(!qsee_close_session(&ctx,loader));CHECK(pins==1 && !list_empty(&qsee->apps));CHECK(open_app(&ctx)==-EHOSTDOWN);teardown();}
 setup();CHECK(open_app(&ctx)>0);strcpy((char *)name_data,"otherxx");
 CHECK(open_app(&ctx)==-EUCLEAN && pins==1 && !shutdown_calls);teardown();
 setup();memset(name_data,'x',sizeof(name_data));CHECK(open_app(&ctx)==-EINVAL && !load_calls);teardown();
 setup();strcpy((char *)name_data,"../bad");CHECK(open_app(&ctx)==-EINVAL);teardown();
 setup();((struct qsee_context *)ctx.data)->next_id=U32_MAX;CHECK(open_app(&ctx)==-EOVERFLOW && !load_calls);teardown();
}
static void resident_tests(void)
{
	int owner, consumer;

	setup();
	strcpy((char *)name_data, "keymaster64");
	CHECK(open_app(&ctx) == -EACCES && !lookup_calls && !load_calls);
	strcpy((char *)name_data, "keymaster");
	CHECK(open_app(&ctx) == -EACCES && !lookup_calls && !load_calls);
	strcpy((char *)name_data, "keymaster64");
	allow_keymaster = true;
	CHECK(open_app(&client) == -ENOENT && !lookup_calls);
	owner = open_app(&ctx);
	CHECK(owner > 0 && lookup_calls == 1 && !load_calls);
	consumer = open_app(&client);
	CHECK(consumer > 0 && lookup_calls == 1);
	CHECK(!qsee_close_session(&ctx, owner) && !shutdown_calls);
	CHECK(!invoke_app(consumer, 4));
	CHECK(!qsee_close_session(&client, consumer));
	CHECK(!shutdown_calls && list_empty(&qsee->apps));
	CHECK(open_app(&client) == -ENOENT);
	CHECK(open_app(&ctx) > 0 && lookup_calls == 2 && !load_calls);
	teardown();
	CHECK(!shutdown_calls);

	for (int failure = 0; failure < 4; failure++) {
		setup();
		allow_keymaster = true;
		strcpy((char *)name_data, "keymaster64");
		int expected = -ENOMEM;

		if (failure == 0)
			fail_alloc = 1; /* Session allocation. */
		else if (failure == 1)
			fail_alloc = 2; /* App reference allocation. */
		else if (failure == 2)
			expected = lookup_error = -ENOENT;
		else {
			resident_id = 0;
			expected = -EPROTO;
		}
		CHECK(open_app(&ctx) == expected);
		CHECK(!load_calls && !shutdown_calls && list_empty(&qsee->apps));
		CHECK(lookup_calls == (failure >= 2));
		teardown();
	}

	setup();
	CHECK(open_app(&ctx) > 0);
	allow_keymaster = true;
	resident_id = 42;
	strcpy((char *)name_data, "keymaster64");
	CHECK(open_app(&ctx) == -EEXIST && !pins && !shutdown_calls);
	CHECK(load_calls == 1 && lookup_calls == 1);
	teardown();
	CHECK(shutdown_calls == 1); /* Only the app we loaded. */

	setup();
	allow_keymaster = true;
	strcpy((char *)name_data, "keymaster64");
	owner = open_app(&ctx);
	consumer = open_app(&client);
	CHECK(owner > 0 && consumer > 0);
	send_error = -EUCLEAN;
	sending = QCOM_QSEECOM_UNRESOLVED;
	CHECK(invoke_app(consumer, 4) == -EUCLEAN && live_tz == 1 && pins == 1);
	CHECK(!qsee_close_session(&ctx, owner));
	CHECK(!qsee_close_session(&client, consumer));
	CHECK(!shutdown_calls && !list_empty(&qsee->apps));
	CHECK(open_app(&ctx) == -EHOSTDOWN && lookup_calls == 1);
	teardown();
}

static void image_tests(void) {
 setup();struct qsee_image_layout l;CHECK(!qsee_image_layout(&fixture,&l) && !l.split && l.packed_size==fixture.size);
 Elf32_Ehdr *e=(void *)firmware_data;Elf32_Phdr *p=(void *)(firmware_data+e->e_phoff);
 p->p_offset=UINT32_MAX;p->p_filesz=4;segments[0]=(struct firmware){.size=4,.data=(u8 *)"1234"};
 CHECK(!qsee_image_layout(&fixture,&l) && l.split && l.packed_size==132);
 u8 out[132];CHECK(!qsee_image_read(NULL,&fixture,"gfp9608",out,sizeof(out)) && !memcmp(out+128,"1234",4));
 CHECK(qsee_image_read(NULL,&fixture,"gfp9608",out,131)==-ENOSPC);
 segments[0].size=3;CHECK(qsee_image_read(NULL,&fixture,"gfp9608",out,sizeof(out))==-EINVAL && !firmware_refs);
 p->p_filesz=UINT32_MAX;CHECK(qsee_image_layout(&fixture,&l)==-EFBIG);
 e->e_phnum=101;CHECK(qsee_image_layout(&fixture,&l)==-EINVAL);
 e->e_phnum=1;e->e_phoff=UINT32_MAX;CHECK(qsee_image_layout(&fixture,&l)==-EINVAL);
 e->e_phoff=sizeof(*e);e->e_ident[EI_CLASS]=ELFCLASS64;CHECK(qsee_image_layout(&fixture,&l)==-EINVAL);teardown();
}
static struct firmware read_fixture(const char *path) {
 FILE *f=fopen(path,"rb");assert(f);assert(!fseek(f,0,SEEK_END));long size=ftell(f);assert(size>0);rewind(f);
 u8 *data=malloc(size);assert(data && fread(data,1,size,f)==(size_t)size);fclose(f);
 return (struct firmware){.data=data,.size=size};
}
static void real_image(const char *dir, const char *output) {
 char path[1024];snprintf(path,sizeof(path),"%s/gfp9608.mdt",dir);fixture=read_fixture(path);
 struct qsee_image_layout l;assert(!qsee_image_layout(&fixture,&l));
 for(unsigned i=0;l.split && i<l.phnum;i++) {
  if(!qsee_segment(&fixture,&l,i,true))continue;
  snprintf(path,sizeof(path),"%s/gfp9608.b%02u",dir,i);segments[i]=read_fixture(path);
 }
 void *out=malloc(l.packed_size);assert(out && !qsee_image_read(NULL,&fixture,"gfp9608",out,l.packed_size));
 FILE *f=fopen(output,"wb");assert(f);assert(fwrite(out,1,l.packed_size,f)==l.packed_size);fclose(f);
 printf("Assembled %zu bytes from the installed firmware fixture\n",l.packed_size);
 for(unsigned i=0;i<100;i++)free((void *)segments[i].data);
 free((void *)fixture.data);free(out);
}
int main(int argc,char **argv) {
 if(argc==3) {real_image(argv[1],argv[2]);return 0;}
 assert(argc==1);staging_pressure_test();diagnostic_tests();listener_tests();app_tests();resident_tests();image_tests();printf("%u frontend checks passed\n",cases);return 0;
}
