#!/usr/bin/env python3
"""Actual MM injection callbacks; fake QMI transport, real GLib tasks/signals.

Usage: python3 DRIVER MM_SOURCE [RESULT_JSON]
GNSS_TEST_CFLAGS/LIBS may provide the host GLib development environment.
No device access. Every scenario runs in an isolated process with fatal warnings.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / 'src/mm-shared-qmi.c'
text = source.read_text()
start = text.index('/* Location: inject assistance data */')
end = text.index('\n/*****************************************************************************/', start)
region = text[start:end]
prefix = r'''
#include <gio/gio.h>
#include <string.h>
typedef GObject MMSharedQmi;
typedef GObject MMIfaceModemLocation;
typedef GObject QmiClient;
typedef GObject QmiClientLoc;
#define MM_SHARED_QMI(x) ((MMSharedQmi *)(x))
#define QMI_CLIENT_LOC(x) ((QmiClientLoc *)(x))
#define QMI_SERVICE_LOC 16
#define QMI_LOC_PREDICTED_ORBITS_DATA_FORMAT_XTRA 0
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_ABORTED G_IO_ERROR_TIMED_OUT
#define MM_CORE_ERROR_TOO_MANY G_IO_ERROR_NO_SPACE
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define QMI_PROTOCOL_ERROR (g_quark_from_static_string("fake-qmi-protocol"))
#define QMI_PROTOCOL_ERROR_NOT_SUPPORTED 94
#define QMI_CORE_ERROR G_IO_ERROR
#define QMI_CORE_ERROR_TLV_NOT_FOUND G_IO_ERROR_NOT_FOUND
#define mm_obj_dbg(self,...) ((void)(self))
#define mm_obj_warn(self,...) ((void)(self))
typedef guint QmiLocIndicationStatus;
typedef struct { guint loc_assistance_data_max_part_size,loc_assistance_data_max_file_size; } Private;
static Private priv={4,128};
static GObject *client;
static Private *get_private(MMSharedQmi *s) { return &priv; }
static gboolean mm_shared_qmi_ensure_client(MMSharedQmi *s,guint service,QmiClient **out,GAsyncReadyCallback cb,gpointer data) { *out=client;return TRUE; }
typedef struct { guint total,parts,part,format;GBytes *bytes;guint status;gboolean status_present,part_present; } Message;
typedef Message QmiMessageLocInjectXtraDataInput;
typedef Message QmiMessageLocInjectXtraDataOutput;
typedef Message QmiIndicationLocInjectXtraDataOutput;
typedef Message QmiMessageLocInjectPredictedOrbitsDataInput;
typedef Message QmiMessageLocInjectPredictedOrbitsDataOutput;
typedef Message QmiIndicationLocInjectPredictedOrbitsDataOutput;
typedef struct { GTask *response;gboolean xtra;guint part; } Request;
static Request *pending;
static guint sends,completions,finalized,accepted_parts;
static gboolean final_ok;
static gchar *final_message;
static const gchar *scenario;
static GArray *wire_parts;
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
static void weak_finalized(gpointer data,GObject *o) { finalized++; }
static gboolean mm_error_from_qmi_loc_indication_status(guint status,GError **error) {
 if(!status)return TRUE;
 g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"indication rejected");return FALSE;
}
static void submit(QmiClientLoc *c,Message *input,gboolean xtra,GAsyncReadyCallback cb,gpointer data) {
 g_assert_null(pending);g_assert_cmpuint(input->total,==,7);g_assert_cmpuint(input->parts,==,2);
 g_assert_cmpuint(input->part,>=,1);g_assert_cmpuint(input->part,<=,2);
 gsize size;const guint8 *b=g_bytes_get_data(input->bytes,&size);
 const guint8 expected[]={11,22,33,44,55,66,77};guint offset=(input->part-1)*4;
 g_assert_cmpuint(size,==,MIN(4,7-offset));g_assert_cmpmem(b,size,expected+offset,size);
 pending=g_new0(Request,1);pending->response=g_task_new(c,NULL,cb,data);pending->xtra=xtra;pending->part=input->part;
 guint encoded=(xtra?100:0)+input->part;g_array_append_val(wire_parts,encoded);sends++;
}
#define API(name,is_xtra) \
static Message *qmi_message_loc_##name##_input_new(void) { return g_new0(Message,1); } \
static void qmi_message_loc_##name##_input_unref(Message *v) { g_clear_pointer(&v->bytes,g_bytes_unref);g_free(v); } \
static gboolean qmi_message_loc_##name##_input_set_total_size(Message *v,guint32 n,GError **e) {v->total=n;return TRUE;} \
static gboolean qmi_message_loc_##name##_input_set_total_parts(Message *v,guint16 n,GError **e) {v->parts=n;return TRUE;} \
static gboolean qmi_message_loc_##name##_input_set_part_number(Message *v,guint16 n,GError **e) {v->part=n;return TRUE;} \
static gboolean qmi_message_loc_##name##_input_set_part_data(Message *v,GArray *a,GError **e) {v->bytes=g_bytes_new(a->data,a->len);return TRUE;} \
static void qmi_client_loc_##name(QmiClientLoc *c,Message *i,guint t,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {submit(c,i,is_xtra,cb,data);} \
static Message *qmi_client_loc_##name##_finish(QmiClientLoc *c,GAsyncResult *res,GError **error) {if(!g_task_propagate_boolean(G_TASK(res),error))return NULL;return g_new0(Message,1);} \
static gboolean qmi_message_loc_##name##_output_get_result(Message *o,GError **e) {return TRUE;} \
static void qmi_message_loc_##name##_output_unref(Message *o) {g_free(o);} \
static gboolean qmi_indication_loc_##name##_output_get_indication_status(Message *o,guint *status,GError **error) {if(!o->status_present){g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"missing status");return FALSE;}*status=o->status;return TRUE;} \
static gboolean qmi_indication_loc_##name##_output_get_part_number(Message *o,guint16 *part,GError **error) {if(!o->part_present){g_set_error_literal(error,QMI_CORE_ERROR,QMI_CORE_ERROR_TLV_NOT_FOUND,"part absent");return FALSE;}*part=o->part;return TRUE;}
API(inject_xtra_data,TRUE)
API(inject_predicted_orbits_data,FALSE)
static gboolean qmi_message_loc_inject_predicted_orbits_data_input_set_format_type(Message *v,guint n,GError **e) {v->format=n;return TRUE;}
/* Keep actual timeout callback/ownership, shorten only its delay. */
static guint test_timer(guint seconds,GSourceFunc callback,gpointer data) {return g_timeout_add(20,callback,data);}
#define g_timeout_add_seconds test_timer
'''
suffix = r'''
static void finished(MMIfaceModemLocation *self,GAsyncResult *res,gpointer data) {
 GError *error=NULL;completions++;
 g_assert_cmpuint(completions,==,1);
 final_ok=mm_shared_qmi_location_inject_assistance_data_finish(self,res,&error);
 if(error){final_message=g_strdup(error->message);g_clear_error(&error);}
}
static void reply(gint failure,gboolean dispatch) {
 g_assert_nonnull(pending);Request *r=g_steal_pointer(&pending);
 if(failure==1)g_task_return_new_error(r->response,QMI_PROTOCOL_ERROR,QMI_PROTOCOL_ERROR_NOT_SUPPORTED,"unsupported");
 else if(failure==2)g_task_return_new_error(r->response,G_IO_ERROR,G_IO_ERROR_TIMED_OUT,"transport timeout");
 else g_task_return_boolean(r->response,TRUE);
 g_object_unref(r->response);g_free(r);if(dispatch)drain();
}
static void indication(gboolean xtra,guint status) {
 Message msg={.status_present=TRUE,.status=status};
 g_signal_emit_by_name(client,xtra?"inject-xtra-data":"inject-predicted-orbits-data",&msg);drain();
}
static void indication_part(gboolean xtra,guint status,guint16 part) {
 Message msg={.status_present=TRUE,.status=status,.part_present=TRUE,.part=part};
 g_signal_emit_by_name(client,xtra?"inject-xtra-data":"inject-predicted-orbits-data",&msg);drain();
}
static void expire(void) {g_usleep(35000);drain();}
int main(int argc,char **argv) {
 scenario=argv[1];wire_parts=g_array_new(FALSE,FALSE,sizeof(guint));
 client=g_object_new(G_TYPE_OBJECT,NULL);g_object_weak_ref(client,weak_finalized,NULL);
 GObject *self=g_object_new(G_TYPE_OBJECT,NULL);g_object_weak_ref(self,weak_finalized,NULL);
 g_signal_new("inject-xtra-data",G_TYPE_OBJECT,G_SIGNAL_RUN_LAST,0,NULL,NULL,NULL,G_TYPE_NONE,1,G_TYPE_POINTER);
 g_signal_new("inject-predicted-orbits-data",G_TYPE_OBJECT,G_SIGNAL_RUN_LAST,0,NULL,NULL,NULL,G_TYPE_NONE,1,G_TYPE_POINTER);
 const guint8 data[]={11,22,33,44,55,66,77};
 mm_shared_qmi_location_inject_assistance_data(self,data,sizeof(data),(GAsyncReadyCallback)finished,NULL);
 gboolean fallback=g_str_has_prefix(scenario,"xtra-");
 if(fallback){g_assert_false(pending->xtra);reply(1,TRUE);g_assert_true(pending->xtra);g_assert_cmpuint(pending->part,==,1);}
 gboolean timeout=strstr(scenario,"timeout")!=NULL;
 gboolean reject=strstr(scenario,"reject")!=NULL;
 gboolean early=strstr(scenario,"early")!=NULL;
 gboolean deferred=strstr(scenario,"deferred")!=NULL;
 gboolean wrong_part=strstr(scenario,"wrong-part")!=NULL;
 gboolean previous_part=strstr(scenario,"previous-part")!=NULL;
 if(timeout) {
  /* Require whole-transaction timeout ownership while its QMI response is pending. */
  expire();g_assert_cmpuint(completions,==,1);g_assert_false(final_ok);
  reply(strstr(scenario,"error")?2:0,TRUE);
  indication(fallback,0);expire();g_assert_cmpuint(completions,==,1);
 } else {
  for(guint part=1;part<=2 && !completions;part++) {
   g_assert_nonnull(pending);g_assert_cmpuint(pending->part,==,part);g_assert_cmpint(pending->xtra,==,fallback);
   if(wrong_part || previous_part) {
    if(wrong_part || part==2) {
     indication_part(fallback,0,wrong_part?9:1);
     reply(0,TRUE);
     g_assert_cmpuint(completions,==,0);g_assert_null(pending);
    } else reply(0,TRUE);
    indication_part(fallback,0,part);
   }
   else if(early) {indication(fallback,reject?1:0);g_assert_cmpuint(completions,==,0);reply(0,TRUE);}
   else if(deferred) {reply(0,FALSE);indication(fallback,reject?1:0);}
   else {reply(0,TRUE);indication(fallback,reject?1:0);}
   if(reject)break;
   if(!pending && !completions)expire();
  }
  if(!completions)expire();
  g_assert_cmpuint(completions,==,1);g_assert_cmpint(final_ok,==,!reject);
  if(reject)g_assert_cmpstr(final_message,==,"indication rejected");
  g_assert_null(pending);
  g_assert_cmpuint(sends,==,(fallback?1:0)+(reject?1:2));
 }
 indication(fallback,0);expire();g_assert_cmpuint(completions,==,1);
 g_assert_null(pending);g_object_unref(self);g_object_unref(client);drain();
 g_assert_cmpuint(finalized,==,2);
 g_free(final_message);g_array_unref(wire_parts);
 g_print("%s: actual multipart callbacks, one completion and both object releases passed\n",scenario);
 return 0;
}
'''
cases = [f'{kind}-{order}' for kind in ('predicted', 'xtra')
         for order in ('late', 'early', 'deferred', 'early-reject',
                       'timeout-late-ack', 'timeout-late-error',
                       'wrong-part', 'previous-part')]
with tempfile.TemporaryDirectory(prefix='gnss-injection-review-',
                                 dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root = Path(directory)
    (root / 'test.c').write_text(prefix + region + suffix)
    flags = os.environ.get('GNSS_TEST_CFLAGS', '').split()
    libs = os.environ.get('GNSS_TEST_LIBS', '').split()
    if not flags:
        flags = subprocess.check_output(['pkg-config', '--cflags', 'gio-2.0'], text=True).split()
        libs = subprocess.check_output(['pkg-config', '--libs', 'gio-2.0'], text=True).split()
    command = ['gcc', '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function',
               '-Wno-unused-parameter', '-Wno-unused-variable', '-Wno-deprecated-declarations',
               '-Wno-misleading-indentation', '-fsanitize=undefined',
               '-fno-sanitize-recover=all', *flags, str(root / 'test.c'), *libs,
               '-o', str(root / 'test')]
    subprocess.run(command, check=True)
    results = []
    for case in cases:
        result = subprocess.run([str(root / 'test'), case], capture_output=True,
                                text=True, timeout=5,
                                env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
        results.append({'case': case, 'exit_code': result.returncode,
                        'stdout': result.stdout, 'stderr': result.stderr})
report = {'source': str(source), 'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
          'driver_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
          'passed': sum(r['exit_code'] == 0 for r in results), 'total': len(results),
          'results': results}
if len(sys.argv) > 2:
    Path(sys.argv[2]).write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=2))
sys.exit(0 if report['passed'] == report['total'] else 1)
