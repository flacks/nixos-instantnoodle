/* Exercise production profile selection and asynchronous request callbacks. */
#include <assert.h>
#include <glib.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <string.h>

#define SND_USE_CASE_VERB_VOICECALL "Voice Call"
#define SND_USE_CASE_VERB_HIFI "HiFi"
#define CALL_AUDIO_MODE_CALL 1
typedef struct {
    guint route_generation, speaker_generation;
    gboolean has_exclusive_voice_routes;
    int requested_mode;
    int card_id, sink_id;
} CadPulse;
typedef struct {
    CadPulse* pulse;
    guint value, route_generation, speaker_generation;
    char *target_profile;
    gboolean observe_only;
} CadPulseOperation;
static int success, profile_requests, port_requests;
static gboolean requested_readiness;
static const char* selected;
static void operation_complete_cb(pa_context* ctx, int result, void* data) {
    CadPulseOperation *op = data;
    requested_readiness = op->target_profile != NULL;
    g_clear_pointer(&op->target_profile, g_free);
    success = result;
}
static void set_output_port(pa_context* ctx, const pa_sink_info* info, int eol, void* data) {
    assert(0);
}
pa_operation* pa_context_set_card_profile_by_index(pa_context* ctx, uint32_t index,
                                                   const char* profile, pa_context_success_cb_t cb,
                                                   void* data) {
    profile_requests++;
    selected = profile;
    cb(ctx, 1, data);
    return (pa_operation*)1;
}
pa_operation* pa_context_get_sink_info_by_index(pa_context* ctx, uint32_t index,
                                                pa_sink_info_cb_t cb, void* data) {
    port_requests++;
    return (pa_operation*)1;
}
void pa_operation_unref(pa_operation* op) {}

/* PRODUCTION FUNCTIONS */

int main(void) {
    pa_card_profile_info2 receiver = {.name = "Voice Call (Earpiece, Mic2)",
                                      .priority = 200,
                                      .available = 1,
                                      .n_sinks = 1,
                                      .n_sources = 1};
    pa_card_profile_info2 speaker = {.name = "Voice Call (Mic2, Speaker2)",
                                     .priority = 150,
                                     .available = 1,
                                     .n_sinks = 1,
                                     .n_sources = 1};
    pa_card_profile_info2 media = {.name = "HiFi (Mic1, Speaker)",
                                   .priority = 8000,
                                   .available = 1,
                                   .n_sinks = 1,
                                   .n_sources = 1};
    pa_card_profile_info2* profiles[] = {&speaker, &media, &receiver};
    pa_card_profile_info2* receiver_profiles[] = {&receiver};
    pa_card_profile_info2* speaker_profiles[] = {&speaker};
    pa_card_profile_info2* mic_profiles[] = {&speaker, &receiver};
    pa_card_port_info ear = {.type = PA_DEVICE_PORT_TYPE_EARPIECE,
                             .direction = PA_DIRECTION_OUTPUT,
                             .n_profiles = 1,
                             .profiles2 = receiver_profiles,
                             .available = PA_PORT_AVAILABLE_UNKNOWN};
    pa_card_port_info spk = {.type = PA_DEVICE_PORT_TYPE_SPEAKER,
                             .direction = PA_DIRECTION_OUTPUT,
                             .n_profiles = 1,
                             .profiles2 = speaker_profiles,
                             .available = PA_PORT_AVAILABLE_UNKNOWN};
    pa_card_port_info mic = {.type = PA_DEVICE_PORT_TYPE_MIC,
                             .direction = PA_DIRECTION_INPUT,
                             .n_profiles = 2,
                             .profiles2 = mic_profiles,
                             .available = PA_PORT_AVAILABLE_UNKNOWN};
    pa_card_port_info* ports[] = {&ear, &spk, &mic};
    pa_card_info card = {.index = 3,
                         .n_profiles = 3,
                         .profiles2 = profiles,
                         .active_profile2 = &media,
                         .n_ports = 3,
                         .ports = ports};
    CadPulse pulse = {.card_id = 3,
                      .sink_id = 7,
                      .route_generation = 2,
                      .has_exclusive_voice_routes = TRUE,
                      .requested_mode = CALL_AUDIO_MODE_CALL};
    CadPulseOperation operation = {.pulse = &pulse, .value = 1, .route_generation = 2};

    assert(voice_route_profile(&card, FALSE) == &receiver);
    assert(voice_route_profile(&card, TRUE) == &speaker);
    ear.available = PA_PORT_AVAILABLE_NO;
    assert(!voice_route_profile(&card, FALSE));
    ear.available = PA_PORT_AVAILABLE_UNKNOWN;
    mic.available = PA_PORT_AVAILABLE_NO;
    assert(!voice_route_profile(&card, TRUE));
    mic.available = PA_PORT_AVAILABLE_UNKNOWN;
    mic.n_profiles = 0;
    assert(!voice_route_profile(&card, FALSE));
    mic.n_profiles = 2;
    /* A mixed-port profile must retain ordinary port selection. */
    ear.profiles2 = speaker_profiles;
    assert(!voice_route_profile(&card, TRUE));
    ear.profiles2 = receiver_profiles;
    /* Enter calls on the receiver, but don't undo Speaker on repeated CALL. */
    set_card_profile(NULL, &card, 0, &operation);
    assert(success == 1 && selected == receiver.name && profile_requests == 1);
    card.active_profile2 = &speaker;
    set_card_profile(NULL, &card, 0, &operation);
    assert(success == 1 && profile_requests == 1);
    /* Both directions use card profiles even when the old sink is gone. */
    pulse.sink_id = -1;
    operation.value = 0;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 1 && selected == receiver.name && profile_requests == 2);
    card.active_profile2 = &receiver;
    operation.value = 1;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 1 && selected == speaker.name && profile_requests == 3);
    /* Existing multi-input profiles must not acquire a new timeout. */
    receiver.n_sources = 2;
    operation.value = 0;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 1 && !requested_readiness);
    receiver.n_sources = 1;
    /* Adoption is read-only: stale state must not change a profile before
     * the independent transmit hold exists. */
    operation.observe_only = TRUE;
    operation.value = 1;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3 && port_requests == 0);
    operation.value = 0;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 1 && requested_readiness && profile_requests == 3);
    receiver.n_sources = 2;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3 && port_requests == 0);
    receiver.n_sources = 1;
    mic.available = PA_PORT_AVAILABLE_NO;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3 && port_requests == 0);
    mic.available = PA_PORT_AVAILABLE_UNKNOWN;
    operation.observe_only = FALSE;
    /* A delayed speaker request cannot undo a newer mode/hangup request. */
    pulse.route_generation++;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3);
    set_card_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3);
    operation.route_generation = pulse.route_generation;
    pulse.speaker_generation++;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3);
    operation.speaker_generation = pulse.speaker_generation;
    /* A new speaker request can share DEFAULT's generation while its card
     * query still reports the receiver profile. It must not restore CALL.
     */
    pulse.requested_mode = 0;
    set_speaker_profile(NULL, &card, 0, &operation);
    assert(success == 0 && profile_requests == 3 && port_requests == 0);
    puts("PASS: exclusive voice profiles, availability, capture, repeated call and stale request");
}
