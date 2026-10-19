// SPDX-License-Identifier: MIT
// One volatile, exact-path cache. Payloads never enter logs or the filesystem.
#define CACHE_PATH "/readwrite/mcfg.tmp"
#define CACHE_CAP 65536U
static unsigned char cache_bytes[CACHE_CAP], cache_staging[CACHE_CAP];
static size_t cache_length, cache_rx_left=1024U*1024U;
static int cache_present;
// Completed uploads retain only their final packet for bounded duplicate ACKs.
#define GRACE_SLOTS 8
struct cache_grace {
    int active, fd;
    struct sockaddr_qrtr peer;
    int64_t deadline;
    unsigned packets;
    size_t length;
    unsigned char final[MAX_BLOCK+4];
};
static struct cache_grace grace_slots[GRACE_SLOTS];
static void grace_close(struct cache_grace *g)
{
    if(g->active)close(g->fd);
    explicit_bzero(g,sizeof(*g));
}
static void grace_clear(void)
{
    for(unsigned i=0;i<GRACE_SLOTS;i++)grace_close(&grace_slots[i]);
}
static void cache_clear(void)
{
    grace_clear();
    explicit_bzero(cache_bytes,sizeof(cache_bytes));
    explicit_bzero(cache_staging,sizeof(cache_staging));
    cache_length=0; cache_present=0;
}
struct cache_write_opts {
    struct read_opts reply;
    size_t expected;
    int has_size, unlink;
};
static int cache_write_options(const unsigned char *b,size_t n,struct cache_write_opts *o)
{
    unsigned op; char path[257];
    if(request(b,n,&op,path) || op!=2 || strcmp(path,CACHE_PATH)) return -1;
    memset(o,0,sizeof(*o));
    o->reply.block=512; o->reply.window=1; o->reply.timeout=1000;
    o->reply.oack[1]=6; o->reply.oack_len=2;
    size_t at=2+strlen(CACHE_PATH)+1+6; unsigned seen=0;
    while(at<n) {
        const unsigned char *end=memchr(b+at,0,n-at);
        if(!end || end==b+at || end-(b+at)>16) return -1;
        char key[17]; size_t len=end-(b+at); memcpy(key,b+at,len);key[len]=0;
        at=(size_t)(end-b)+1;
        if(at==n) return -1;
        end=memchr(b+at,0,n-at);
        if(!end || end==b+at || end-(b+at)>9) return -1;
        size_t v=0;
        for(const unsigned char *q=b+at;q<end;q++) {
            if(*q<'0'||*q>'9') return -1;
            v=v*10+*q-'0';
        }
        unsigned bit;
        if(!strcmp(key,"blksize")) { bit=1; if(v<8||v>MAX_BLOCK)return -1; o->reply.block=v; }
        else if(!strcmp(key,"wsize")) { bit=2; if(v<1||v>32)return -1; v=1; }
        else if(!strcmp(key,"timeoutms")) { bit=4; if(v<100||v>5000)return -1; o->reply.timeout=v; }
        else if(!strcmp(key,"tsize")) { bit=8; if(v>CACHE_CAP)return -1; o->has_size=1;o->expected=v; }
        else if(!strcmp(key,"unlink")) { bit=16;if(v>1)return -1;o->unlink=1;v=0; }
        else return -1;
        if(seen&bit)return -1;
        seen|=bit;
        if(append_opt(&o->reply,key,v))return -1;
        at=(size_t)(end-b)+1;
    }
    if(o->unlink && (seen & ~(1U|4U|16U)))return -1;
    return 0;
}
// Diagnostic only: fixed key names, bounded decimal values; never raw strings.
static const char *const cache_meta_keys[]={"blksize","wsize","timeoutms","tsize","unlink","seek","append","rsize"};
struct cache_meta { unsigned present,duplicate,unknown,malformed; uint32_t values[8]; };
static int cache_metadata(const unsigned char *b,size_t n,struct cache_meta *m)
{
    unsigned op;char path[257];memset(m,0,sizeof(*m));
    if(request(b,n,&op,path)||op!=2||strcmp(path,CACHE_PATH))return 0;
    size_t at=2+strlen(CACHE_PATH)+1+6;
    while(at<n) {
        const unsigned char *key=b+at,*end=memchr(key,0,n-at);
        if(!end||end==key){m->malformed=1;break;}
        size_t kn=end-key;at=(size_t)(end-b)+1;
        if(at==n){m->malformed=1;break;}
        const unsigned char *value=b+at;end=memchr(value,0,n-at);
        if(!end||end==value){m->malformed=1;break;}
        at=(size_t)(end-b)+1;
        unsigned k;
        for(k=0;k<8;k++)if(kn==strlen(cache_meta_keys[k])&&!memcmp(key,cache_meta_keys[k],kn))break;
        if(k==8){m->unknown++;continue;}
        if(end-value>9){m->malformed=1;continue;}
        uint32_t v=0;const unsigned char *q;
        for(q=value;q<end;q++){if(*q<'0'||*q>'9')break;v=v*10+*q-'0';}
        if(q!=end){m->malformed=1;continue;}
        if(m->present&(1U<<k)){m->duplicate|=1U<<k;continue;}
        m->present|=1U<<k;m->values[k]=v;
    }
    return 1;
}
static void cache_metadata_log(const unsigned char *b,size_t n)
{
    struct cache_meta m;if(!cache_metadata(b,n,&m))return;
    printf("cache WRQ options present=%u duplicate=%u unknown=%u malformed=%u",m.present,m.duplicate,m.unknown,m.malformed);
    for(unsigned i=0;i<8;i++)if(m.present&(1U<<i))printf(" %s=%u",cache_meta_keys[i],m.values[i]);
    putchar('\n');
}
static void cache_metadata_tests(void)
{
    struct cache_meta m;
    static const unsigned char req[]="\0\2" CACHE_PATH "\0octet\0blksize\0" "7680\0wsize\0" "10\0timeoutms\0" "1000\0";
    assert(sizeof(req)-1==65 && cache_metadata(req,sizeof(req)-1,&m));
    assert(m.present==7 && m.values[0]==7680 && m.values[1]==10 && m.values[2]==1000 && !m.malformed);
    static const unsigned char bad[]="\0\2" CACHE_PATH "\0octet\0private\0secret\0unlink\0" "1\0unlink\0" "0\0seek\0" "nonnumeric\0";
    assert(cache_metadata(bad,sizeof(bad)-1,&m));
    assert(m.unknown==1 && m.present==16 && m.duplicate==16 && m.values[4]==1 && m.malformed);
    for(size_t n=0;n<sizeof(req)-1;n++){(void)cache_metadata(req,n,&m);}
    static const unsigned char other[]="\0\2/readwrite/other\0octet\0tsize\0" "1\0";
    assert(!cache_metadata(other,sizeof(other)-1,&m));
    puts("cache metadata tests passed: exact WRQ only, fixed keys, decimal bounds, duplicates, unknown redaction, truncation");
}
struct cache_upload_state { size_t length, last; int complete; };
// 1 accepted/duplicate, 0 wrong peer, -1 malformed, -2 capacity/size failure.
static int cache_data(struct cache_upload_state *s,const struct cache_write_opts *o,
                      const unsigned char *b,size_t n,int peer_ok)
{
    if(!peer_ok)return 0;
    if(n<4 || n>o->reply.block+4 || b[0]!=0 || b[1]!=3)return -1;
    size_t block=(unsigned)b[2]*256+b[3],len=n-4;
    if(s->last && block==s->last) {
        size_t old_offset=(block-1)*o->reply.block;
        if(old_offset>s->length || s->length-old_offset!=len ||
           memcmp(cache_staging+old_offset,b+4,len))return -1;
        return 1;
    }
    if(s->complete || block!=s->last+1)return -1;
    if(len>CACHE_CAP-s->length || (o->has_size && s->length+len>o->expected))return -2;
    if(len<o->reply.block && o->has_size && s->length+len!=o->expected)return -2;
    memcpy(cache_staging+s->length,b+4,len);s->length+=len;s->last=block;
    if(len<o->reply.block) {
        explicit_bzero(cache_bytes,sizeof(cache_bytes));
        memcpy(cache_bytes,cache_staging,s->length);
        cache_length=s->length;cache_present=1;s->complete=1;
    }
    return 1;
}
static int grace_keep(int fd,const struct sockaddr_qrtr *peer,
                      const struct cache_upload_state *s,const struct cache_write_opts *o,
                      int64_t deadline,unsigned packets)
{
    for(unsigned i=0;i<GRACE_SLOTS;i++) {
        struct cache_grace *g=&grace_slots[i];
        if(g->active && now_ms()>=g->deadline)grace_close(g);
        if(g->active)continue;
        size_t offset=(s->last-1)*o->reply.block;
        size_t length=s->length-offset;
        g->active=1;g->fd=fd;g->peer=*peer;g->packets=packets;
        g->deadline=now_ms()+2*o->reply.timeout;
        if(g->deadline>deadline)g->deadline=deadline;
        g->length=length+4;
        g->final[0]=0;g->final[1]=3;g->final[2]=s->last>>8;g->final[3]=s->last&255;
        memcpy(g->final+4,cache_staging+offset,length);
        return 1;
    }
    return 0;
}
// All callers poll one primary socket. Service completed uploads alongside it,
// including while an RRQ is waiting for ACKs; no threads or shared-cache races.
static int grace_poll(struct pollfd *primary,nfds_t count,int timeout)
{
    if(count!=1){errno=EINVAL;return -1;}
    int64_t caller_deadline=timeout<0?INT64_MAX:now_ms()+timeout;
    for(;;) {
    struct pollfd fds[1+GRACE_SLOTS];int indices[GRACE_SLOTS];nfds_t n=1;
    fds[0]=primary[0];
    int64_t now=now_ms();
    int wait_ms=timeout<0?-1:(int)(caller_deadline>now?caller_deadline-now:0);
    for(unsigned i=0;i<GRACE_SLOTS;i++) {
        struct cache_grace *g=&grace_slots[i];
        if(g->active && (now>=g->deadline || !cache_rx_left || g->packets>=16384))grace_close(g);
        if(!g->active)continue;
        int left=(int)(g->deadline-now);
        if(wait_ms<0 || left<wait_ms)wait_ms=left;
        indices[n-1]=i;fds[n++]=(struct pollfd){.fd=g->fd,.events=POLLIN};
    }
    int ready=(poll)(fds,n,wait_ms);
    primary[0].revents=fds[0].revents;
    if(ready<0)return ready;
    for(nfds_t j=1;j<n;j++) {
        struct cache_grace *g=&grace_slots[indices[j-1]];
        if(now_ms()>=g->deadline || !cache_rx_left){grace_close(g);continue;}
        if(!(fds[j].revents&POLLIN)) {
            if(fds[j].revents&(POLLERR|POLLHUP|POLLNVAL))grace_close(g);
            continue;
        }
        unsigned char b[MAX_BLOCK+4];struct sockaddr_qrtr sender={0};
        struct iovec iov={.iov_base=b,.iov_len=sizeof(b)};
        struct msghdr msg={.msg_name=&sender,.msg_namelen=sizeof(sender),.msg_iov=&iov,.msg_iovlen=1};
        ssize_t got=recvmsg(g->fd,&msg,0);
        if(got<0)continue;
        g->packets++;
        if((msg.msg_flags&MSG_TRUNC) || (size_t)got>cache_rx_left)cache_rx_left=0;
        else {
            cache_rx_left-=(size_t)got;
            if(same_peer(&sender,msg.msg_namelen,&g->peer) && (size_t)got==g->length && !memcmp(b,g->final,g->length)) {
                unsigned char ack[]={0,4,g->final[2],g->final[3]};
                if(budget_send(g->fd,ack,sizeof(ack),0)!=(ssize_t)sizeof(ack))grace_close(g);
            }
        }
        explicit_bzero(b,sizeof(b));
        if(!cache_rx_left || g->packets>=16384)grace_close(g);
    }
    if(primary[0].revents)return 1;
    if(now_ms()>=caller_deadline)return 0;
    }
}
static void cache_upload(const struct sockaddr_qrtr *peer,const struct cache_write_opts *o,int64_t outer_deadline)
{
    struct sockaddr_qrtr local;int fd=bound_socket(&local);
    if(fd<0)return;
    if(connect(fd,(const struct sockaddr *)peer,sizeof(*peer))){close(fd);return;}
    if(o->unlink) {
        int existed=cache_present;cache_clear();
        const unsigned char *reply=existed?o->reply.oack:missing_reply;
        size_t n=existed?o->reply.oack_len:sizeof(missing_reply);
        int sent=budget_send(fd,reply,n,0)==(ssize_t)n;
        printf("cache unlink existed=%d sent=%d memory-only=1\n",existed,sent);
        close(fd);return;
    }
    explicit_bzero(cache_staging,sizeof(cache_staging));
    struct cache_upload_state s={0};
    unsigned char ack[4]={0,4,0,0};
    int64_t now=now_ms(),deadline=now+15000,next=now;
    if(deadline>outer_deadline)deadline=outer_deadline;
    unsigned retries=0,packets=0;int retained=0;
    printf("cache WRQ accepted block=%zu window=1 cap=%u memory-only=1\n",o->reply.block,CACHE_CAP);
    while(now_ms()<deadline && packets<16384 && cache_rx_left) {
        now=now_ms();
        if(now>=next) {
            if(retries++>=4)break;
            const unsigned char *reply=s.last||o->reply.oack_len==2?ack:o->reply.oack;
            size_t n=s.last||o->reply.oack_len==2?sizeof(ack):o->reply.oack_len;
            if(budget_send(fd,reply,n,0)!=(ssize_t)n)break;
            next=now+o->reply.timeout;
        }
        struct pollfd p={.fd=fd,.events=POLLIN};int ready=poll(&p,1,50);
        if(ready<0){if(errno==EINTR)continue;break;}
        if(!ready)continue;
        unsigned char data[MAX_BLOCK+4];struct sockaddr_qrtr sender={0};socklen_t sl=sizeof(sender);
        struct iovec iov={.iov_base=data,.iov_len=sizeof(data)};
        struct msghdr msg={.msg_name=&sender,.msg_namelen=sl,.msg_iov=&iov,.msg_iovlen=1};
        ssize_t n=recvmsg(fd,&msg,0);sl=msg.msg_namelen;
        if(n<0)continue;
        packets++;
        if(msg.msg_flags&MSG_TRUNC){explicit_bzero(data,sizeof(data));cache_rx_left=0;break;}
        if((size_t)n>cache_rx_left){explicit_bzero(data,sizeof(data));cache_rx_left=0;break;}
        cache_rx_left-=(size_t)n;
        int result=(size_t)n>sizeof(data)?-1:cache_data(&s,o,data,(size_t)n,same_peer(&sender,sl,peer));
        explicit_bzero(data,sizeof(data));
        if(result<0){
            static const unsigned char full[]={0,5,0,3,'l','i','m','i','t',0};
            if(result==-2)(void)budget_send(fd,full,sizeof(full),0);
            break;
        }
        if(!result)continue;
        ack[2]=s.last>>8;ack[3]=s.last&255;
        if(budget_send(fd,ack,sizeof(ack),0)!=(ssize_t)sizeof(ack))break;
        retries=0;next=now_ms()+o->reply.timeout;
        if(s.complete){
            retained=grace_keep(fd,peer,&s,o,deadline,packets);
            break;
        }
    }
    printf("cache WRQ complete=%d bytes=%zu packets=%u rx_remaining=%zu memory-only=1\n",s.complete,s.length,packets,cache_rx_left);
    explicit_bzero(cache_staging,sizeof(cache_staging));if(!retained)close(fd);
}
struct cache_test_sink { unsigned data_packets; size_t length; unsigned char bytes[16]; };
static int cache_test_emit(void *ctx,const unsigned char *b,size_t n)
{
    struct cache_test_sink *sink=ctx;
    if(n>=4 && b[1]==3) {
        assert(n-4<=sizeof(sink->bytes));
        memcpy(sink->bytes,b+4,n-4);sink->length=n-4;sink->data_packets++;
    }
    return 0;
}
static void cache_tests(void)
{
    cache_metadata_tests();
    struct cache_write_opts o;
    static const unsigned char wrq[]="\0\2" CACHE_PATH "\0octet\0blksize\0" "8\0wsize\0" "10\0tsize\0" "9\0";
    assert(!cache_write_options(wrq,sizeof(wrq)-1,&o));
    assert(o.reply.block==8 && o.reply.window==1 && o.expected==9);
    assert(memmem(o.reply.oack,o.reply.oack_len,"wsize\0" "1\0",8));
    struct cache_upload_state s={0};
    unsigned char a[]={0,3,0,1,1,2,3,4,5,6,7,8},b[]={0,3,0,2,9};
    cache_clear();
    assert(!cache_data(&s,&o,a,sizeof(a),0)&&!s.length);
    assert(cache_data(&s,&o,a,sizeof(a),1)==1 && !cache_present);
    assert(cache_data(&s,&o,a,sizeof(a),1)==1 && s.length==8);
    assert(cache_data(&s,&o,b,sizeof(b),1)==1 && s.complete && cache_length==9);
    assert(cache_data(&s,&o,b,sizeof(b),1)==1 && cache_length==9);
    assert(!memcmp(cache_bytes,a+4,8) && cache_bytes[8]==9);
    static const unsigned char rrq[]="\0\1" CACHE_PATH "\0octet\0seek\0" "8\0tsize\0" "0\0";
    struct read_opts r;assert(!file_read_options(rrq,sizeof(rrq)-1,&r,CACHE_PATH,cache_bytes,cache_length));
    assert(r.data==cache_bytes && r.seek==8 && r.length==1);
    struct transfer transfer;struct cache_test_sink sink={0};
    assert(!start_transfer(&transfer,&r,0,15000,cache_test_emit,&sink));
    unsigned char ack0[]={0,4,0,0},ack1[]={0,4,0,1};
    assert(!step_transfer(&transfer,ack0,4,1,1,cache_test_emit,&sink));
    assert(sink.data_packets==1 && sink.length==1 && sink.bytes[0]==9);
    assert(step_transfer(&transfer,ack1,4,1,2,cache_test_emit,&sink)==1);
    assert(!start_transfer(&transfer,&r,0,10,cache_test_emit,&sink));
    assert(step_transfer(&transfer,NULL,0,0,10,cache_test_emit,&sink)==-1);
    struct cache_upload_state failed={0};
    assert(cache_data(&failed,&o,b,sizeof(b),1)<0 && cache_length==9);
    o.expected=0;assert(cache_data(&failed,&o,a,sizeof(a),1)==-2 && cache_length==9);
    o.has_size=0;failed.length=CACHE_CAP;failed.last=8192;
    unsigned char over[]={0,3,32,1,1};
    assert(cache_data(&failed,&o,over,sizeof(over),1)==-2 && cache_length==9);
    static const unsigned char bad[]="\0\2" CACHE_PATH "\0octet\0blksize\0" "8\0blksize\0" "8\0";
    assert(cache_write_options(bad,sizeof(bad)-1,&o));
    static const unsigned char unlink[]="\0\2" CACHE_PATH "\0octet\0unlink\0" "1\0";
    assert(!cache_write_options(unlink,sizeof(unlink)-1,&o)&&o.unlink);
    static const unsigned char observed[]="\0\2" CACHE_PATH "\0octet\0blksize\0" "7680\0timeoutms\0" "1000\0unlink\0" "0\0";
    static const unsigned char expected_oack[]="\0\6blksize\0" "7680\0timeoutms\0" "1000\0unlink\0" "0\0";
    assert(sizeof(observed)-1==65 && !cache_write_options(observed,sizeof(observed)-1,&o) && o.unlink);
    assert(o.reply.oack_len==sizeof(expected_oack)-1 && !memcmp(o.reply.oack,expected_oack,sizeof(expected_oack)-1));
    static const unsigned char wrong_value[]="\0\2" CACHE_PATH "\0octet\0unlink\0" "2\0";
    static const unsigned char write_mix[]="\0\2" CACHE_PATH "\0octet\0unlink\0" "0\0tsize\0" "1\0";
    static const unsigned char window_mix[]="\0\2" CACHE_PATH "\0octet\0unlink\0" "0\0wsize\0" "10\0";
    assert(cache_write_options(wrong_value,sizeof(wrong_value)-1,&o));
    assert(cache_write_options(write_mix,sizeof(write_mix)-1,&o));
    assert(cache_write_options(window_mix,sizeof(window_mix)-1,&o));
    puts("cache unlink tests passed: observed zero plus block/timeout, exact OACK, unrelated combinations rejected");
    cache_clear();memset(&s,0,sizeof(s));memset(&o,0,sizeof(o));o.reply.block=8;
    unsigned char empty[]={0,3,0,1};assert(cache_data(&s,&o,empty,4,1)==1 && cache_present && !cache_length);
    static const unsigned char empty_rrq[]="\0\1" CACHE_PATH "\0octet\0";
    assert(!file_read_options(empty_rrq,sizeof(empty_rrq)-1,&r,CACHE_PATH,cache_bytes,cache_length));
    memset(&sink,0,sizeof(sink));assert(!start_transfer(&transfer,&r,0,15000,cache_test_emit,&sink));
    assert(sink.data_packets==1 && sink.length==0);
    cache_clear();
    puts("RAM cache tests passed: atomic create, duplicate DATA/final, peer, range/source, overflow, empty and unlink parsing");
}
