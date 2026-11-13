"""Exercise the real timer.c deadline block with controlled clock values.

Author: Jean Lucas <jean@4ray.co>
This compiles a narrow source excerpt, not a substitute timer implementation.
It proves scheduling arithmetic; it does not suspend the host or test PID 1.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def deadline_block(path):
    source=path.read_text()
    anchor=source.index('case TIMER_UNIT_INACTIVE:')
    start=source.index('if (!time_change)',anchor)
    end=source.index('if (!found_monotonic)',start)
    return source[start:end]


def harness(block,shift_function):
    return r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint64_t usec_t;
enum { CLOCK_MONOTONIC=1, CLOCK_BOOTTIME_ALARM=9 };
enum { TIMER_ACTIVE, TIMER_BOOT, TIMER_STARTUP, TIMER_UNIT_ACTIVE, TIMER_UNIT_INACTIVE };
typedef struct { usec_t monotonic, realtime; } dual_timestamp;
typedef struct { usec_t monotonic, boottime; } triple_timestamp;
typedef struct { dual_timestamp last_trigger; bool wake; } Timer;
typedef struct { int base; usec_t next_elapse, value; bool disabled; } TimerValue;
#define TIMER_MONOTONIC_CLOCK(t) ((t)->wake ? CLOCK_BOOTTIME_ALARM : CLOCK_MONOTONIC)
#define IN_SET(x,a,b,c) ((x)==(a) || (x)==(b) || (x)==(c))
static usec_t clock_mono,clock_boot;
typedef int clockid_t;
#define USEC_INFINITY UINT64_MAX
static usec_t usec_add(usec_t a,usec_t b) { assert(UINT64_MAX-a>=b);return a+b; }
static usec_t usec_sub_unsigned(usec_t a,usec_t b) { return a>b ? a-b : 0; }
static int map_clock_id(int clock) { return clock==CLOCK_BOOTTIME_ALARM ? 7 : clock; }
static usec_t now(int clock) { return clock==CLOCK_MONOTONIC ? clock_mono : clock_boot; }
'''+shift_function+r'''
static bool dual_timestamp_is_set(const dual_timestamp *t) { return t->realtime>0; }
static usec_t triple_timestamp_by_clock(const triple_timestamp *t,int clock) {
    return clock==CLOCK_MONOTONIC ? t->monotonic : t->boottime;
}
static int check(const char *name,int kind,bool wake,bool time_change,usec_t base,
                 usec_t cached,usec_t interval,usec_t last,usec_t mono,usec_t boot,
                 bool expected_disabled,usec_t expected_deadline) {
    Timer timer={.last_trigger={.monotonic=last,.realtime=last?1:0},.wake=wake};
    TimerValue value={.base=kind,.next_elapse=cached,.value=interval};
    Timer *t=&timer;TimerValue *v=&value;triple_timestamp ts={.monotonic=mono,.boottime=boot};
    clock_mono=mono;clock_boot=boot;
    for(int once=0;once<1;once++) {
'''+block+r'''
    }
    if(v->disabled!=expected_disabled || v->next_elapse!=expected_deadline) {
        fprintf(stderr,"%s: disabled=%d deadline=%llu; wanted %d/%llu\n",name,v->disabled,
                (unsigned long long)v->next_elapse,expected_disabled,(unsigned long long)expected_deadline);
        return 1;
    }
    return 0;
}
int main(void) {
    int failures=0;
    /* Recorded activation, sleep gap and first deadline, rounded to microseconds. */
    const usec_t activation=34496701463ULL,deadline=35086701463ULL,gap=20472235ULL;
    const usec_t now_boot=35086862945ULL,now_mono=now_boot-gap;
    failures+=check("recorded suspend must not rearm",TIMER_ACTIVE,true,false,activation,
                    deadline,590000000ULL,now_mono,now_mono,now_boot,true,deadline);
    failures+=check("no suspend",TIMER_ACTIVE,true,false,100,160,60,161,162,162,true,160);
    failures+=check("pending sibling keeps its original deadline",TIMER_ACTIVE,true,false,
                    100,400,300,139,140,170,false,400);
    failures+=check("repeating active timer still recalculates",TIMER_UNIT_ACTIVE,true,false,
                    139,160,60,139,140,170,false,229);
    failures+=check("repeating inactive timer still recalculates",TIMER_UNIT_INACTIVE,true,false,
                    140,160,60,139,140,170,false,230);
    failures+=check("first activation computes deadline",TIMER_ACTIVE,true,false,
                    100,0,60,0,100,130,false,190);
    failures+=check("new activation replaces old cache",TIMER_ACTIVE,true,false,
                    200,160,60,139,200,230,false,290);
    failures+=check("time-change preserves existing deadline",TIMER_ACTIVE,true,true,
                    100,160,60,139,140,170,false,160);
    failures+=check("non-waking timer remains monotonic",TIMER_ACTIVE,false,false,
                    100,160,60,161,162,192,true,160);
    failures+=check("boot oneshot retains its deadline",TIMER_BOOT,true,false,
                    0,60,60,61,62,92,true,60);
    failures+=check("startup oneshot is preserved",TIMER_STARTUP,true,false,
                    100,160,60,139,140,170,true,160);
    failures+=check("strict deadline equality remains unchanged",TIMER_ACTIVE,true,false,
                    100,160,60,139,140,160,false,160);
    printf("12 actual-C scheduling cases; failures=%d\n",failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
'''


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('timer_source',type=Path)
    parser.add_argument('--cc',default='cc')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='systemd-timer-clock-') as tmp:
        source=Path(tmp)/'clock.c';binary=Path(tmp)/'clock'
        time_util=args.timer_source.parent.parent/'basic/time-util.c'
        util=time_util.read_text()
        shift=util[util.index('usec_t usec_shift_clock('):util.index('\nbool in_utc_timezone(')]
        source.write_text(harness(deadline_block(args.timer_source),shift))
        subprocess.run([args.cc,'-std=c11','-Wall','-Wextra','-Werror','-O2',str(source),'-o',str(binary)],check=True)
        return subprocess.run([str(binary)],check=False).returncode


if __name__=='__main__':raise SystemExit(main())
