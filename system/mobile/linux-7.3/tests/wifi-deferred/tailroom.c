// SPDX-License-Identifier: GPL-2.0-only
/* Single station. Stand in for hardware and the scheduler. No key bytes. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum { NL80211_IFTYPE_STATION, NL80211_IFTYPE_AP, NL80211_IFTYPE_AP_VLAN,
       NL80211_IFTYPE_NAN_DATA };
enum { WLAN_CIPHER_SUITE_WEP40, WLAN_CIPHER_SUITE_WEP104, WLAN_CIPHER_SUITE_TKIP,
       WLAN_CIPHER_SUITE_CCMP, WLAN_CIPHER_SUITE_CCMP_256, WLAN_CIPHER_SUITE_GCMP,
       WLAN_CIPHER_SUITE_GCMP_256, WLAN_CIPHER_SUITE_AES_CMAC, WLAN_CIPHER_SUITE_BIP_CMAC_256,
       WLAN_CIPHER_SUITE_BIP_GMAC_128, WLAN_CIPHER_SUITE_BIP_GMAC_256 };
enum { KEY_FLAG_TAINTED = 1, KEY_FLAG_UPLOADED_TO_HARDWARE = 2 };
enum { IEEE80211_KEY_FLAG_GENERATE_MMIC = 1, IEEE80211_KEY_FLAG_PUT_MIC_SPACE = 2,
       IEEE80211_KEY_FLAG_RESERVE_TAILROOM = 4, IEEE80211_KEY_FLAG_PAIRWISE = 8,
       IEEE80211_KEY_FLAG_PUT_IV_SPACE = 16, IEEE80211_KEY_FLAG_GENERATE_IV = 32 };
enum { SET_KEY, DISABLE_KEY };
struct sta_info { bool uploaded; int sta; };
struct ops { bool set_key; };
struct local { struct ops *ops; };
struct ieee80211_sub_if_data {
	struct { int type, active_links; } vif;
	int crypto_tx_tailroom_needed_cnt, crypto_tx_tailroom_pending_dec;
	struct { struct { struct ieee80211_sub_if_data *vlans; } ap; } u;
	struct ieee80211_sub_if_data *next;
	struct ieee80211_key *key_list;
};
struct ieee80211_key {
	struct ieee80211_sub_if_data *sdata;
	struct local *local;
	struct sta_info *sta;
	struct ieee80211_key *next;
	struct { int flags, cipher, link_id; } conf;
	int flags, sets, removes;
};
static int warnings;
#define BIT(n) (1 << (n))
#define list_for_each_entry(k, head, member) for ((k) = *(head); (k); (k) = (k)->next)
#define list_for_each_entry_rcu list_for_each_entry
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define lockdep_assert_wiphy(...) ((void)0)
#define synchronize_net() ((void)0)
#define might_sleep() ((void)0)
#define ieee80211_hw_check(...) false
#define ieee80211_sdata_running(s) true
#define WARN_ON(cond) assert(!(cond))
#define WARN_ON_ONCE(cond) do { if (cond) warnings++; } while (0)
#define sdata_err(...) assert(false)
#define ieee80211_debugfs_key_remove(k) ((void)0)
#define wiphy_delayed_work_queue(...) ((void)0)
#define ieee80211_key_free_common(k) ((void)0)
#define drv_set_key(l, op, s, station, conf) ((void)(station), driver(key, op))

static int driver(struct ieee80211_key *key, int op)
{
	assert(!(key->flags & KEY_FLAG_TAINTED));
	if (op == SET_KEY)
		key->sets++;
	else
		key->removes++;
	return 0;
}

/* CALLBACKS */

static void exercise(bool baseline, bool tainted, bool uploaded, int space,
		     int delay, int repeats, bool mixed)
{
	struct ops hw = { true }, sw = { false };
	struct local dev = { uploaded ? &hw : &sw }, offload = { &hw };
	struct ieee80211_sub_if_data s = {
		.vif.type = NL80211_IFTYPE_STATION,
		.crypto_tx_tailroom_needed_cnt = 4, .crypto_tx_tailroom_pending_dec = 2,
	};
	struct ieee80211_key other = { .local = &offload, .sdata = &s };
	struct ieee80211_key k = {
		.sdata = &s, .local = &dev, .next = mixed ? &other : NULL,
		.conf = { space | IEEE80211_KEY_FLAG_PAIRWISE, WLAN_CIPHER_SUITE_CCMP, -1 },
		.flags = (tainted ? KEY_FLAG_TAINTED : 0) |
			 (uploaded ? KEY_FLAG_UPLOADED_TO_HARDWARE : 0),
	};

	warnings = 0;
	s.key_list = &k;
	for (int i = 0; i < repeats; i++) {
		ieee80211_reenable_keys(&s);
		assert(!s.crypto_tx_tailroom_pending_dec);
		assert(!!(k.flags & KEY_FLAG_TAINTED) == tainted);
		assert(!!(k.flags & KEY_FLAG_UPLOADED_TO_HARDWARE) == (!tainted && uploaded));
		assert(k.sets == (!tainted && uploaded ? i + 1 : 0));
		assert(other.sets == (mixed ? i + 1 : 0));
		if (!baseline)
			assert(s.crypto_tx_tailroom_needed_cnt == (tainted || !uploaded || space));
	}
	ieee80211_key_disable_hw_accel(&k);
	assert(k.removes == (!tainted && uploaded));
	__ieee80211_key_destroy(&k, delay != 0);
	if (delay == 2)
		ieee80211_delayed_tailroom_dec(&s);
	ieee80211_free_keys_iface(&s);
	if (mixed) {
		ieee80211_key_disable_hw_accel(&other);
		assert(other.removes == 1);
		__ieee80211_key_destroy(&other, false);
	}
	close_check(&s);
	assert(!s.crypto_tx_tailroom_pending_dec);
	if (baseline) {
		assert(warnings == 2 && s.crypto_tx_tailroom_needed_cnt == -1);
	} else {
		assert(!warnings && !s.crypto_tx_tailroom_needed_cnt);
	}
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "baseline")) {
		exercise(true, true, false, 0, 1, 1, false);
		exercise(true, true, true, IEEE80211_KEY_FLAG_RESERVE_TAILROOM, 1, 1, false);
		exercise(false, true, true, 0, 1, 1, false);
		puts("PASS original underflow and close warnings reproduced twice, offload control clean");
		return 0;
	}
	assert(!strcmp(argv[1], "candidate"));
	int cases = 0;
	const int space[] = { 0, IEEE80211_KEY_FLAG_GENERATE_MMIC,
		IEEE80211_KEY_FLAG_PUT_MIC_SPACE, IEEE80211_KEY_FLAG_RESERVE_TAILROOM };
	for (int tainted = 0; tainted <= 1; tainted++)
	for (int hw = 0; hw <= 1; hw++)
	for (unsigned n = 0; n < sizeof(space)/sizeof(space[0]); n++)
	for (int delay = 0; delay <= 2; delay++)
	for (int repeats = 1; repeats <= 2; repeats++)
	for (int mixed = 0; mixed <= 1; mixed++) {
		exercise(false, tainted, hw, space[n], delay, repeats, mixed);
		cases++;
	}
	printf("PASS %d station cases, balanced counters and no invalidated key sent to driver\n", cases);
}
