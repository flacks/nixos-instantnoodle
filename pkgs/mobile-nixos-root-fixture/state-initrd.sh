# Included after the verified-root checks and fresh startup-state mounts.
# Destructive setup is reachable ONLY in this disposable x86 VM fixture.
fixture_state_action=
# Kernel command-line arguments are space-delimited words, not lines.
# shellcheck disable=SC2013
for arg in $(cat /proc/cmdline); do
  case "$arg" in fixture.state_action=*) fixture_state_action="${arg#fixture.state_action=}" ;; esac
done
case "$fixture_state_action" in
  seed|seed-hostile|seed-symlink|seed-counter-link|seed-bad-data|seed-bad-fs|unlock|wrong-key|recovery) ;;
  *) reject_fixture state-action ;;
esac
state_backing=/run/mobile-state-backing
state_target=/mnt-root/var/lib/mobile-data
mkdir -m 0700 "$state_backing" || reject_fixture state-setup
mkdir -p "$state_target" || reject_fixture state-setup

state_recovery() {
  if mountpoint -q "$state_target"; then umount "$state_target" || reject_fixture state-cleanup; fi
  if mountpoint -q "$state_backing"; then umount "$state_backing" || reject_fixture state-cleanup; fi
  if test -e /dev/mapper/mobile-state-fixture; then
    cryptsetup close mobile-state-fixture || reject_fixture state-cleanup
  fi
  printf 'recovery:%s\n' "$1" > /run/mobile-state-result
}

state_layout_valid() {
  # Never follow links into /etc, /nix or other state. Only this directory and
  # one bounded regular data file are consumed. Ignore all other disk paths.
  test -d "$state_backing/data" && test ! -L "$state_backing/data" || return 1
  test "$(stat -c '%u:%g:%a' "$state_backing/data")" = 0:0:700 || return 1
  state_counter="$state_backing/data/counter"
  test -f "$state_counter" && test ! -L "$state_counter" || return 1
  test "$(stat -c '%u:%g:%a:%h' "$state_counter")" = 0:0:600:1 || return 1
  state_length=$(stat -c %s "$state_counter") || return 1
  test "$state_length" -gt 1 && test "$state_length" -le 10 || return 1
  state_value=$(cat "$state_counter") || return 1
  case "$state_value" in ''|*[!0-9]*) return 1 ;; esac
  test "$state_length" -eq "$((${#state_value} + 1))" || return 1
  test "$state_value" -lt 999999999 || return 1
  # Command substitution strips NULs/newlines; compare the original bytes too.
  printf '%s\n' "$state_value" | cmp -s - "$state_counter" || return 1
}

state_open() {
  if test "$fixture_state_action" = recovery; then state_recovery requested; return; fi
  if ! test -b /dev/vdb; then state_recovery missing; return; fi
  if test "$(blockdev --getsize64 /dev/vdb)" != 134217728; then state_recovery size; return; fi
  # Deliberately public credentials, weak KDF and fixed device for this test.
  # This models key delivery only; it is not a hardware key-release policy.
  printf 'INSECURE PUBLIC MOBILE STATE FIXTURE KEY\n' > /run/mobile-state-key
  chmod 0600 /run/mobile-state-key
  case "$fixture_state_action" in
    seed*)
      cryptsetup luksFormat --batch-mode --type luks2 --pbkdf pbkdf2 \
        --pbkdf-force-iterations 1000 --key-file /run/mobile-state-key /dev/vdb || reject_fixture state-seed
      ;;
  esac
  if ! cryptsetup isLuks /dev/vdb; then state_recovery header; return; fi
  if test "$fixture_state_action" = wrong-key; then printf 'WRONG PUBLIC FIXTURE KEY\n' > /run/mobile-state-key; fi
  if ! cryptsetup open --type luks2 --batch-mode --key-file /run/mobile-state-key /dev/vdb mobile-state-fixture; then
    state_recovery unlock; return
  fi
  rm /run/mobile-state-key
  case "$fixture_state_action" in
    seed*)
      mke2fs -t ext4 -F -q -E lazy_itable_init=0,lazy_journal_init=0 /dev/mapper/mobile-state-fixture || reject_fixture state-seed
      mount -t ext4 -o rw,nosuid,nodev,noexec /dev/mapper/mobile-state-fixture "$state_backing" || reject_fixture state-seed
      mkdir -m 0700 "$state_backing/data"
      printf '0\n' > "$state_backing/data/counter"
      chmod 0600 "$state_backing/data/counter"
      case "$fixture_state_action" in
        seed-hostile)
          mkdir -p "$state_backing/etc/systemd/system/multi-user.target.wants" \
            "$state_backing/nix/var/nix/profiles" "$state_backing/data/systemd/system"
          cat > "$state_backing/etc/systemd/system/mobile-state-canary.service" <<'UNIT'
[Service]
Type=oneshot
ExecStart=/bin/sh -c 'touch /run/mobile-state-pwned'
UNIT
          ln -s ../mobile-state-canary.service "$state_backing/etc/systemd/system/multi-user.target.wants/mobile-state-canary.service"
          cp "$state_backing/etc/systemd/system/mobile-state-canary.service" "$state_backing/data/systemd/system/evil.service"
          printf 'attacker startup config\n' > "$state_backing/etc/mobile-root-fixture"
          ln -s /nix/store/00000000000000000000000000000000-absent "$state_backing/nix/var/nix/profiles/system"
          # A leftover uncommitted write must not become the selected counter.
          printf '999999\n' > "$state_backing/data/counter.next"
          ;;
        seed-symlink) mv "$state_backing/data" "$state_backing/other"; ln -s other "$state_backing/data" ;;
        seed-counter-link) mv "$state_backing/data/counter" "$state_backing/other"; ln -s ../other "$state_backing/data/counter" ;;
        seed-bad-data) printf '1\000' > "$state_backing/data/counter" ;;
      esac
      umount "$state_backing" || reject_fixture state-seed
      if test "$fixture_state_action" = seed-bad-fs; then
        dd if=/dev/zero of=/dev/mapper/mobile-state-fixture bs=4096 count=1 conv=notrunc || reject_fixture state-seed
      fi
      ;;
  esac
  # Inspect without replaying a journal. Recheck after the writable mount in
  # case journal replay changes the directory entries that will be bound.
  if ! mount -t ext4 -o ro,noload,nosuid,nodev,noexec /dev/mapper/mobile-state-fixture "$state_backing"; then
    state_recovery filesystem; return
  fi
  if ! state_layout_valid; then state_recovery layout; return; fi
  umount "$state_backing" || reject_fixture state-cleanup
  if ! mount -t ext4 -o rw,nosuid,nodev,noexec /dev/mapper/mobile-state-fixture "$state_backing"; then
    state_recovery filesystem; return
  fi
  if ! state_layout_valid; then state_recovery layout; return; fi
  mount --bind "$state_backing/data" "$state_target" || reject_fixture state-bind
  mount -o remount,bind,rw,nosuid,nodev,noexec "$state_target" || reject_fixture state-bind
  umount "$state_backing" || reject_fixture state-cleanup
  printf 'unlocked\n' > /run/mobile-state-result
}
state_open
rm -f /run/mobile-state-key
rmdir "$state_backing" || reject_fixture state-cleanup
