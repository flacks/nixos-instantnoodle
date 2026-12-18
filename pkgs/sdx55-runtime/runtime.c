// SPDX-License-Identifier: MIT
// Bounded adaptation of tqftpserv's Qualcomm RRQ/OACK/DATA/ACK flow.
// Reference: linux-msm/tqftpserv c2559a26098f6d2b36a946ef0b6ad02223264c3e.
// Fixed compiled-in immutable module; no request-driven filesystem operations.
#define _GNU_SOURCE
#include <sys/socket.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "firmware_blob.h"
static size_t wire_left = 8U*1024*1024;
static ssize_t budget_send(int fd, const void *buf, size_t n, int flags)
{
    if (n > wire_left) { errno=ENOSPC; return -1; }
    ssize_t r=send(fd,buf,n,flags);
    if(r>0) wire_left-=(size_t)r;
    return r;
}
#include <poll.h>
static int grace_poll(struct pollfd *, nfds_t, int);
#define poll(f,n,t) grace_poll(f,n,t)
#define send budget_send
#include "check_common.h"
#undef send

#define MODULE_PATH "/readonly/firmware/image/modem_pr/so/662_0_0.mbn"
#define MODULE_SIZE 605940U
#define MAX_BLOCK 8192U
struct read_opts {
    size_t block, window, seek, length;
    const unsigned char *data;
    unsigned timeout;
    unsigned char oack[256]; size_t oack_len;
};
static int append_opt(struct read_opts *r,const char *key,size_t value)
{
    size_t k=strlen(key)+1;
    if(r->oack_len+k+24>sizeof(r->oack)) return -1;
    memcpy(r->oack+r->oack_len,key,k); r->oack_len+=k;
    int n=snprintf((char *)r->oack+r->oack_len,sizeof(r->oack)-r->oack_len,"%zu",value);
    if(n<0 || (size_t)n>=sizeof(r->oack)-r->oack_len) return -1;
    r->oack_len+=(size_t)n+1; return 0;
}
static int file_read_options(const unsigned char *b,size_t n,struct read_opts *r,
                             const char *name,const unsigned char *data,size_t size)
{
    unsigned op; char path[257];
    if(request(b,n,&op,path) || op!=1 || strcmp(path,name)) return -1;
    memset(r,0,sizeof(*r)); r->block=512; r->window=1; r->timeout=1000;
    r->oack[1]=6; r->oack_len=2; r->data=data;
    const unsigned char *p=(const unsigned char *)memchr(b+2,0,n-2)+7;
    size_t rsize=0; unsigned seen=0;
    while(p<b+n) {
        const unsigned char *end=memchr(p,0,b+n-p);
        if(!end || end==p || end-p>16) return -1;
        char key[17]; size_t k=end-p; memcpy(key,p,k); key[k]=0; p=end+1;
        end=memchr(p,0,b+n-p);
        if(!end || end==p || end-p>9) return -1;
        size_t v=0;
        for(const unsigned char *q=p;q<end;q++) {
            if(*q<'0'||*q>'9') return -1;
            v=v*10+*q-'0';
        }
        unsigned bit;
        if(!strcmp(key,"blksize")) { bit=1; if(v<8||v>MAX_BLOCK) return -1; r->block=v; }
        else if(!strcmp(key,"wsize")) { bit=2; if(v<1||v>32) return -1; r->window=v; }
        else if(!strcmp(key,"timeoutms")) { bit=4; if(v<100||v>5000) return -1; r->timeout=v; }
        else if(!strcmp(key,"tsize")) { bit=8; if(v) return -1; v=size; }
        else if(!strcmp(key,"rsize")) { bit=16; if(!v||v>size) return -1; rsize=v; }
        else if(!strcmp(key,"seek")) { bit=32; if(v>size) return -1; r->seek=v; }
        else return -1;
        if(seen&bit) return -1;
        seen|=bit;
        if(append_opt(r,key,v)) return -1;
        p=end+1;
    }
    r->length=size-r->seek;
    if(rsize && rsize<r->length) r->length=rsize;
    // Avoid block number wrap in this bounded diagnostic.
    if(r->length/r->block+1>65535) return -1;
    return 0;
}

struct immutable_file { const char *path; const unsigned char *bytes; size_t size; };
static const struct immutable_file immutable_files[]={
    {MODULE_PATH,firmware_blob,MODULE_SIZE},
    {"/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_hw/mbn_hw.dig",mcfg_hw_dig,sizeof(mcfg_hw_dig)},
    {"/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_hw/mbn_hw.txt",mcfg_hw_txt,sizeof(mcfg_hw_txt)},
    {"/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_sw/mbn_sw.dig",mcfg_sw_dig,sizeof(mcfg_sw_dig)},
    {"/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_sw/mbn_sw.txt",mcfg_sw_txt,sizeof(mcfg_sw_txt)},
};
static int read_options(const unsigned char *b,size_t n,struct read_opts *r)
{
    for(size_t i=0;i<sizeof(immutable_files)/sizeof(immutable_files[0]);i++) {
        const struct immutable_file *f=&immutable_files[i];
        if(!file_read_options(b,n,r,f->path,f->bytes,f->size))return 0;
    }
    return -1;
}

typedef int (*emit_fn)(void *,const unsigned char *,size_t);
struct transfer {
    struct read_opts r;
    size_t acked,sent,final;
    int oack_pending, result; // 0 active, 1 ACK-complete, 2 remote-end, -1 failed
    unsigned retries;
    int64_t deadline,next_retry;
};
static int emit_window(struct transfer *t,int64_t now,emit_fn emit,void *ctx)
{
    if(t->oack_pending) {
        if(emit(ctx,t->r.oack,t->r.oack_len)) return t->result=-1;
    } else {
        unsigned char b[MAX_BLOCK+4];
        size_t last=t->acked+t->r.window;
        if(last>t->final) last=t->final;
        for(size_t block=t->acked+1;block<=last;block++) {
            size_t offset=(block-1)*t->r.block;
            size_t len=t->r.length-offset;
            if(len>t->r.block) len=t->r.block;
            b[0]=0; b[1]=3; b[2]=block>>8; b[3]=block&255;
            memcpy(b+4,t->r.data+t->r.seek+offset,len);
            int emitted=emit(ctx,b,len+4);
            explicit_bzero(b,sizeof(b));
            if(emitted) return t->result=-1;
            t->sent=block;
        }
    }
    t->next_retry=now+t->r.timeout;
    return 0;
}
static int start_transfer(struct transfer *t,const struct read_opts *r,
                          int64_t now,int64_t deadline,emit_fn emit,void *ctx)
{
    memset(t,0,sizeof(*t)); t->r=*r;
    t->final=r->length/r->block+1;
    t->oack_pending=r->oack_len>2;
    t->deadline=deadline<now+15000?deadline:now+15000;
    return emit_window(t,now,emit,ctx);
}
static int step_transfer(struct transfer *t,const unsigned char *b,size_t n,
                         int peer_ok,int64_t now,emit_fn emit,void *ctx)
{
    if(t->result) return t->result;
    if(now>=t->deadline) return t->result=-1;
    if(peer_ok && b) {
        if(n>=4 && b[0]==0 && b[1]==5) {
            return t->result=(b[2]==0 && b[3]==9)?2:-1;
        }
        if(n!=4 || b[0]!=0 || b[1]!=4) return t->result=-1;
        size_t ack=(unsigned)b[2]*256+b[3];
        if(t->oack_pending) {
            if(ack) return t->result=-1;
            t->oack_pending=0; t->retries=0;
            return emit_window(t,now,emit,ctx);
        }
        if(ack>t->sent) return t->result=-1;
        if(ack>t->acked) {
            t->acked=ack; t->retries=0;
            if(ack==t->final) return t->result=1;
            return emit_window(t,now,emit,ctx);
        }
    }
    if(now>=t->next_retry) {
        if(++t->retries>3) return t->result=-1;
        return emit_window(t,now,emit,ctx);
    }
    return 0;
}
static int socket_emit(void *ctx,const unsigned char *b,size_t n)
{
    int fd=*(int *)ctx;
    return budget_send(fd,b,n,0)==(ssize_t)n?0:-1;
}
// A missing ELF request cannot be inferred from an incomplete journal.
// Emit a positive receipt only for a full serving window with real MCFG
// traffic and no module request, including requests with invalid options.
struct startup_progress {
    unsigned module_requests;
    int checked,hw_ack,sw_ack,ambiguous;
};
static void observe_read(struct startup_progress *p,const struct read_opts *r,int result)
{
    if(result!=1 || r->seek || r->length!=32) return;
    if(r->data==mcfg_hw_dig) p->hw_ack=1;
    if(r->data==mcfg_sw_dig) p->sw_ack=1;
}
static int observe_request(struct startup_progress *p,const unsigned char *b,size_t n,
                           int flags,unsigned *op,char path[257])
{
    if((flags&MSG_TRUNC) || request(b,n,op,path)) {
        p->ambiguous=1;
        return -1;
    }
    if(*op==1 && !strcmp(path,MODULE_PATH)) p->module_requests++;
    return 0;
}
static int module_skipped(const struct startup_progress *p,int fd,int64_t now,int64_t deadline)
{
    if(now<deadline || !p->checked || !p->hw_ack || !p->sw_ack ||
       p->module_requests || p->ambiguous) return 0;
    // A synchronous transfer on a different socket can occupy the last
    // part of the window. Even an empty datagram is outstanding work.
    unsigned char byte;
    return recv(fd,&byte,1,MSG_DONTWAIT|MSG_PEEK)<0 &&
           (errno==EAGAIN || errno==EWOULDBLOCK);
}
static void serve_read(const struct sockaddr_qrtr *peer,const struct read_opts *r,int64_t deadline,
                       struct startup_progress *progress)
{
    struct sockaddr_qrtr local;
    int fd=bound_socket(&local);
    if(fd<0) return;
    if(connect(fd,(const struct sockaddr *)peer,sizeof(*peer))) { close(fd); return; }
    printf("RRQ accepted seek=%zu length=%zu block=%zu window=%zu timeoutms=%u\n",
           r->seek,r->length,r->block,r->window,r->timeout); fflush(stdout);
    struct transfer t; int64_t now=now_ms();
    start_transfer(&t,r,now,deadline,socket_emit,&fd);
    unsigned incoming=0;
    while(!t.result && incoming<4096) {
        struct pollfd p={.fd=fd,.events=POLLIN};
        int ready=poll(&p,1,100);
        if(ready<0) { if(errno==EINTR) continue; t.result=-1; break; }
        unsigned char b[64]; struct sockaddr_qrtr sender={0}; socklen_t sl=sizeof(sender);
        ssize_t n=ready?recvfrom(fd,b,sizeof(b),MSG_TRUNC,(struct sockaddr *)&sender,&sl):-1;
        int valid=n>=0 && (size_t)n<=sizeof(b) && same_peer(&sender,sl,peer);
        if(n>=0) incoming++;
        step_transfer(&t,n>=0?b:NULL,n>=0?(size_t)n:0,valid,now_ms(),socket_emit,&fd);
        explicit_bzero(b,sizeof(b));
    }
    size_t acknowledged=t.acked*r->block;
    if(acknowledged>r->length) acknowledged=r->length;
    observe_read(progress,r,t.result);
    printf("RRQ result=%d acked_blocks=%zu acked_bytes=%zu sent_through_block=%zu wire_remaining=%zu\n",
           t.result,t.acked,acknowledged,t.sent,wire_left); fflush(stdout);
    close(fd);
}

// Deterministic simulated modem: inspect actual outgoing DATA and feed ACKs.
struct fake { struct read_opts r; size_t budget,bytes,last; unsigned sends; };
static int fake_emit(void *v,const unsigned char *b,size_t n)
{
    struct fake *f=v;
    if(n>f->budget) return -1;
    f->budget-=n; f->sends++;
    if(b[1]==3) {
        size_t block=(unsigned)b[2]*256+b[3],off=(block-1)*f->r.block;
        assert(off<=f->r.length && n>=4 && n-4<=f->r.length-off);
        assert(!memcmp(b+4,firmware_blob+f->r.seek+off,n-4));
        f->bytes+=n-4; f->last=block;
    } else assert(b[1]==6);
    return 0;
}
/* The synthetic filesystem has no mcfg.tmp. Answer only a well-formed RRQ. */
static int missing_cache_request(const unsigned char *b, size_t n)
{
    unsigned op; char path[257];
    if (request(b,n,&op,path) || op!=1 || strcmp(path,"/readwrite/mcfg.tmp")) return 0;
    size_t at=2+strlen(path)+1+6;
    while (at<n) {
        const unsigned char *key_end=memchr(b+at,0,n-at);
        if (!key_end || key_end==b+at) return 0;
        const char *key=(const char *)(b+at);
        if (strcmp(key,"blksize") && strcmp(key,"wsize") && strcmp(key,"timeoutms") &&
            strcmp(key,"tsize") && strcmp(key,"seek") && strcmp(key,"rsize")) return 0;
        at=(size_t)(key_end-b)+1;
        if (at==n) return 0;
        const unsigned char *value_end=memchr(b+at,0,n-at);
        if (!value_end || value_end==b+at || value_end-(b+at)>20) return 0;
        for (const unsigned char *v=b+at;v<value_end;v++) if (*v<'0'||*v>'9') return 0;
        at=(size_t)(value_end-b)+1;
    }
    return 1;
}
static const unsigned char missing_reply[]={0,5,0,1,'F','i','l','e',' ','n','o','t',' ','f','o','u','n','d',0};
static void reply_missing_cache(const struct sockaddr_qrtr *peer)
{
    struct sockaddr_qrtr local;
    int fd=bound_socket(&local);
    if(fd<0) return;
    int sent=0;
    if(!connect(fd,(const struct sockaddr *)peer,sizeof(*peer)))
        sent=budget_send(fd,missing_reply,sizeof(missing_reply),0)==(ssize_t)sizeof(missing_reply);
    close(fd);
    printf("mcfg.tmp file-not-found sent=%d filesystem_ops=0\n",sent);
}
static void missing_cache_tests(void)
{
    static const unsigned char ok[]="\0\1/readwrite/mcfg.tmp\0octet\0tsize\0" "0\0";
    assert(missing_cache_request(ok,sizeof(ok)-1));
    for(size_t i=0;i<sizeof(ok)-1;i++) {
        /* A complete bare RRQ is independently valid. */
        if(i!=2+strlen("/readwrite/mcfg.tmp")+1+6) assert(!missing_cache_request(ok,i));
    }
    static const unsigned char wrq[]="\0\2/readwrite/mcfg.tmp\0octet\0";
    static const unsigned char suffix[]="\0\1/readwrite/mcfg.tmp.private\0octet\0";
    static const unsigned char firewall[]="\0\1/readwrite/ota_firewall/ruleset\0octet\0";
    static const unsigned char bad[]="\0\1/readwrite/mcfg.tmp\0octet\0unlink\0" "1\0";
    assert(!missing_cache_request(wrq,sizeof(wrq)-1));
    assert(!missing_cache_request(suffix,sizeof(suffix)-1));
    assert(!missing_cache_request(firewall,sizeof(firewall)-1));
    assert(!missing_cache_request(bad,sizeof(bad)-1));
    assert(sizeof(missing_reply)==19 && missing_reply[1]==5 && missing_reply[3]==1 && missing_reply[18]==0);
    puts("missing-cache tests passed: exact RRQ, malformed options, WRQ/suffix/firewall rejection, ERROR1 wire format");
}

#include "cache.h"

static void immutable_file_tests(void)
{
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0,pair));
    struct startup_progress progress={0};
    for(size_t i=0;i<sizeof(immutable_files)/sizeof(immutable_files[0]);i++) {
        const struct immutable_file *f=&immutable_files[i];
        unsigned char packet[256]={0,1};size_t len=strlen(f->path);
        memcpy(packet+2,f->path,len+1);memcpy(packet+3+len,"octet",6);
        struct read_opts r;assert(!read_options(packet,len+9,&r));
        assert(r.data==f->bytes && r.length==f->size && r.seek==0);
        observe_read(&progress,&r,2);
        assert(!module_skipped(&progress,pair[0],120000,120000));
        observe_read(&progress,&r,1);
        packet[1]=2;assert(read_options(packet,len+9,&r));
    }
    assert(!module_skipped(&progress,pair[0],120000,120000));
    progress.checked=1;
    assert(!module_skipped(&progress,pair[0],119999,120000));
    assert(module_skipped(&progress,pair[0],120000,120000));
    static const unsigned char req[]="\0\1" MODULE_PATH "\0octet\0bad\0";
    unsigned op; char path[257];
    // A module request arrived during a different transfer at timeout.
    assert(send(pair[1],req,sizeof(req)-1,0)==(ssize_t)sizeof(req)-1);
    assert(!module_skipped(&progress,pair[0],120000,120000));
    unsigned char data[sizeof(req)];
    assert(recv(pair[0],data,sizeof(data),MSG_DONTWAIT)==(ssize_t)sizeof(req)-1);
    assert(!memcmp(req,data,sizeof(req)-1));
    assert(!module_skipped(&progress,-1,120000,120000));
    struct startup_progress clean=progress;
    assert(observe_request(&progress,req,sizeof(req)-1,MSG_TRUNC,&op,path)<0);
    assert(!module_skipped(&progress,pair[0],120000,120000));
    progress=clean;
    assert(observe_request(&progress,req,2+strlen(MODULE_PATH)+1,0,&op,path)<0);
    assert(!module_skipped(&progress,pair[0],120000,120000));
    progress=clean;
    assert(!observe_request(&progress,req,sizeof(req)-1,0,&op,path));
    assert(progress.module_requests==1 && !module_skipped(&progress,pair[0],120000,120000));
    assert(send(pair[1],req,0,0)==0);
    assert(!module_skipped(&clean,pair[0],120000,120000));
    close(pair[0]); close(pair[1]);
    puts("listener tests passed: pending, malformed, truncated and empty datagrams, receive errors");
    puts("immutable file tests passed: five exact RRQ paths, sizes, source selection and WRQ rejection");
}
static void transfer_tests(void)
{
    check_tests(); missing_cache_tests(); cache_tests(); immutable_file_tests(); assert(firmware_blob_len==MODULE_SIZE);
    static const unsigned char req[]="\0\1" MODULE_PATH "\0octet\0blksize\0" "512\0wsize\0" "4\0seek\0" "17\0rsize\0" "1024\0tsize\0" "0\0";
    struct read_opts r; assert(!read_options(req,sizeof(req)-1,&r));
    assert(r.seek==17 && r.length==1024 && r.window==4);
    assert(memmem(r.oack,r.oack_len,"tsize\0" "605940\0",13));
    for(size_t n=sizeof(req)-3;n<sizeof(req)-1;n++) assert(read_options(req,n,&r));
    assert(!read_options(req,sizeof(req)-1,&r));
    struct fake f={.r=r,.budget=8*1024*1024}; struct transfer t;
    assert(!start_transfer(&t,&r,0,5000,fake_emit,&f));
    unsigned char ack[]={0,4,0,0};
    unsigned before=f.sends;
    assert(!step_transfer(&t,ack,4,0,10,fake_emit,&f) && f.sends==before);
    assert(!step_transfer(&t,ack,4,1,20,fake_emit,&f));
    assert(t.sent==3 && f.bytes==1024); // exact block multiple requires empty DATA3
    assert(!step_transfer(&t,NULL,0,0,1020,fake_emit,&f));
    assert(f.bytes==2048); // dropped ACK retransmits same bounded range
    ack[3]=3; assert(step_transfer(&t,ack,4,1,1030,fake_emit,&f)==1);
    assert(t.acked==3);
    // EOF and non-block-aligned partial reads.
    r.seek=MODULE_SIZE-13; r.length=13; r.oack_len=2;
    f=(struct fake){.r=r,.budget=1000};
    assert(!start_transfer(&t,&r,0,5000,fake_emit,&f) && f.bytes==13);
    ack[3]=1; assert(step_transfer(&t,ack,4,1,1,fake_emit,&f)==1);
    r.seek=MODULE_SIZE; r.length=0;
    f=(struct fake){.r=r,.budget=1000};
    assert(!start_transfer(&t,&r,0,5000,fake_emit,&f) && f.bytes==0 && t.sent==1);
    assert(step_transfer(&t,ack,4,1,1,fake_emit,&f)==1);
    // Wire budget and hard deadline fail closed.
    f=(struct fake){.r=r,.budget=3}; assert(start_transfer(&t,&r,0,5000,fake_emit,&f)==-1);
    f=(struct fake){.r=r,.budget=1000}; start_transfer(&t,&r,0,100,fake_emit,&f);
    assert(step_transfer(&t,ack,4,1,100,fake_emit,&f)==-1);
    static const unsigned char bad[]="\0\1" MODULE_PATH "\0octet\0seek\0" "605941\0";
    assert(read_options(bad,sizeof(bad)-1,&r));
    static const unsigned char duplicate[]="\0\1" MODULE_PATH "\0octet\0wsize\0" "1\0wsize\0" "2\0";
    assert(read_options(duplicate,sizeof(duplicate)-1,&r));
    static const unsigned char overflow[]="\0\1" MODULE_PATH "\0octet\0rsize\0" "9999999999\0";
    assert(read_options(overflow,sizeof(overflow)-1,&r));
    // Full file, multiple cumulative windows.
    static const unsigned char full[]="\0\1" MODULE_PATH "\0octet\0blksize\0" "7680\0wsize\0" "10\0";
    assert(!read_options(full,sizeof(full)-1,&r));
    f=(struct fake){.r=r,.budget=8*1024*1024}; start_transfer(&t,&r,0,15000,fake_emit,&f);
    int64_t tick=1; ack[2]=ack[3]=0; step_transfer(&t,ack,4,1,tick++,fake_emit,&f);
    while(!t.result) {
        ack[2]=t.sent>>8; ack[3]=t.sent&255;
        step_transfer(&t,ack,4,1,tick++,fake_emit,&f);
    }
    assert(t.result==1 && f.bytes==MODULE_SIZE);
    puts("RRQ simulation passed: full/partial/EOF, windows, retransmit, peer, option and resource bounds");
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"--self-test")) { transfer_tests(); return 0; }
    if(argc!=2 || strcmp(argv[1],"--serve-module")) return 2;
    if(require_supported_device()) return 2;
    if(firmware_blob_len!=MODULE_SIZE) {
        fputs("Refusing: embedded runtime firmware has an unexpected size\n",stderr);
        return 2;
    }
    struct rlimit no_core={0,0}; if(setrlimit(RLIMIT_CORE,&no_core)) return 1;
    alarm(130);
    struct sockaddr_qrtr local; int fd=bound_socket(&local); if(fd<0) return 1;
    struct sockaddr_qrtr ns={.sq_family=AF_QIPCRTR,.sq_node=local.sq_node,.sq_port=QRTR_PORT_CTRL};
    struct qrtr_ctrl_pkt ad=advertisement(local.sq_node,local.sq_port);
    if(sendto(fd,&ad,sizeof(ad),0,(struct sockaddr *)&ns,sizeof(ns))!=sizeof(ad)) { close(fd); return 1; }
    wire_left-=sizeof(ad);
    int64_t start=now_ms(),deadline=start+120000;
    if(start<0) { close(fd); return 1; }
    printf("runtime module advertised uptime_ms=%lld service=4096 version=3 node=%u port=%u file_size=%u sha256=dd00d2422751b0cdbdfb67428c45f70254c43c6e013fda10bc2731cd87b35148\n",(long long)start,local.sq_node,local.sq_port,MODULE_SIZE); fflush(stdout);
    unsigned packets=0,checks=0,reads=0,writes=0; int exists=0;
    struct startup_progress progress={0};
    int skipped=0;
    // Only the deadline can close a complete window. Caps and listener
    // failures cannot authorize recovery, even if they coincide with expiry.
    while(packets<256 && checks<16 && reads<32 && writes<8 && wire_left>512) {
        int64_t now=now_ms();
        if(now<0) break;
        if(now>=deadline) {
            skipped=module_skipped(&progress,fd,now,deadline);
            break;
        }
        struct pollfd p={.fd=fd,.events=POLLIN}; int ready=poll(&p,1,100);
        if(ready<0) { if(errno==EINTR) continue; break; }
        if(!ready) continue;
        if(p.revents&(POLLERR|POLLHUP|POLLNVAL)) break;
        unsigned char b[4096]; struct sockaddr_qrtr peer={0}; socklen_t sl=sizeof(peer);
        struct iovec iov={.iov_base=b,.iov_len=sizeof(b)};
        struct msghdr msg={.msg_name=&peer,.msg_namelen=sl,.msg_iov=&iov,.msg_iovlen=1};
        ssize_t n=recvmsg(fd,&msg,0);sl=msg.msg_namelen;
        if(n<0) {
            if(errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK) continue;
            break;
        }
        packets++;
        if(sl!=sizeof(peer) || peer.sq_family!=AF_QIPCRTR || (size_t)n>sizeof(b)) {
            progress.ambiguous=1;
            continue;
        }
        if(peer.sq_node!=3 || peer.sq_port==QRTR_PORT_CTRL) continue;
        unsigned op; char path[257];
        if(!observe_request(&progress,b,(size_t)n,msg.msg_flags,&op,path)) {
            printf("request opcode=%u path=%s bytes=%zd elapsed_ms=%lld\n",op,path,n,(long long)(now_ms()-start));
        }
        if(msg.msg_flags&MSG_TRUNC) continue;
        cache_metadata_log(b,(size_t)n);
        struct opts o; struct read_opts r; struct cache_write_opts cw;
        if(!options(b,(size_t)n,&o)) {
            checks++;
            if(exchange(&peer,&o,&exists,deadline)) puts("server-check incomplete");
            else if(!o.unlink) progress.checked=1;
        }
        else if(!read_options(b,(size_t)n,&r)) { reads++; serve_read(&peer,&r,deadline,&progress); }
        else if(!cache_write_options(b,(size_t)n,&cw)) { writes++; cache_upload(&peer,&cw,deadline); }
        else if(cache_present && !file_read_options(b,(size_t)n,&r,CACHE_PATH,cache_bytes,cache_length)) { reads++; serve_read(&peer,&r,deadline,&progress); }
        else if(!cache_present && missing_cache_request(b,(size_t)n)) reply_missing_cache(&peer);
        else puts("outside fixed module/check policy or unsupported options; no response");
        explicit_bzero(b,sizeof(b)); fflush(stdout);
    }
    close(fd);
    cache_clear();
    int64_t end=now_ms();
    if(skipped)
        puts("runtime window expired module_requests=0 server_check=1 hw_ack=1 sw_ack=1 listener_empty=1");
    printf("runtime closed checks=%u reads=%u packets=%u wire_bytes=%zu request_filesystem_ops=0 uptime_ms=%lld\n",checks,reads,packets,8U*1024*1024-wire_left,(long long)end);
    return 0;
}
