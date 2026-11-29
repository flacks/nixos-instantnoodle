{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.chargeThreshold;

  chargeLimit = pkgs.writeShellApplication {
    name = "instantnoodle-charge-limit";
    runtimeInputs = [
      pkgs.coreutils
      pkgs.util-linux
    ];
    text = ''
      set -euo pipefail

      find_battery() {
        local supply type

        for supply in "$power_supply_root"/*; do
          [[ -d "$supply" && -r "$supply/type" ]] || continue
          read -r type < "$supply/type"
          [[ "$type" == Battery ]] || continue
          [[ -r "$supply/charge_control_start_threshold" ]] || continue
          [[ -r "$supply/charge_control_end_threshold" ]] || continue
          printf '%s\n' "$supply"
          return 0
        done

        return 1
      }

      require_percent() {
        local value=$1
        [[ "$value" == 0 || "$value" =~ ^[1-9][0-9]{0,2}$ ]] || return 1
        ((10#$value <= 100))
      }

      read_percent_file() {
        local path=$1 label=$2
        local value extra fd

        exec {fd}< "$path"
        if ! IFS= read -r -u "$fd" value; then
          exec {fd}<&-
          printf 'Invalid %s: missing newline\n' "$label" >&2
          return 1
        fi
        if IFS= read -r -u "$fd" extra || [[ -n "$extra" ]]; then
          exec {fd}<&-
          printf 'Invalid %s: extra data\n' "$label" >&2
          return 1
        fi
        exec {fd}<&-
        require_percent "$value" || {
          printf 'Invalid %s: %s\n' "$label" "$value" >&2
          return 1
        }
        printf '%s\n' "$((10#$value))"
      }

      verify_pair() {
        local expected_start=$1 expected_end=$2 actual_start actual_end

        actual_start=$(read_percent_file "$start_path" "start threshold readback")
        actual_end=$(read_percent_file "$end_path" "end threshold readback")
        if ((actual_start != expected_start || actual_end != expected_end)); then
          printf 'Threshold readback mismatch: expected %s/%s got %s/%s\n' \
            "$expected_start" "$expected_end" "$actual_start" "$actual_end" >&2
          return 1
        fi
      }

      command=''${1:-status}
      case "$command" in
        status) [[ $# == 0 || $# == 1 ]] ;;
        apply) [[ $# == 3 ]] ;;
        *) false ;;
      esac || {
        printf 'Usage: instantnoodle-charge-limit {status|apply START END}\n' >&2
        exit 2
      }

      power_supply_root=/sys/class/power_supply
      lock_path=/run/lock/instantnoodle-charge-threshold.lock
      if ((EUID != 0)) && [[ -n ''${INSTANTNOODLE_CHARGE_TEST_ROOT:-} ]]; then
        power_supply_root=$INSTANTNOODLE_CHARGE_TEST_ROOT
        lock_path=$power_supply_root/.charge-threshold.lock
      fi

      exec {lock_fd}> "$lock_path"
      flock -x "$lock_fd"

      battery=$(find_battery) || {
        printf 'No battery with charge-threshold controls is available\n' >&2
        exit 1
      }
      start_path="$battery/charge_control_start_threshold"
      end_path="$battery/charge_control_end_threshold"

      case "$command" in
        status)
          start=$(read_percent_file "$start_path" "current start threshold")
          end=$(read_percent_file "$end_path" "current end threshold")
          ((start <= end)) || {
            printf 'Invalid current threshold pair: %s/%s\n' "$start" "$end" >&2
            exit 1
          }
          printf 'battery=%s start=%s end=%s\n' "''${battery##*/}" "$start" "$end"
          ;;
        apply)
          start=$2
          end=$3
          require_percent "$start" || {
            printf 'Invalid start threshold: %s\n' "$start" >&2
            exit 2
          }
          require_percent "$end" || {
            printf 'Invalid end threshold: %s\n' "$end" >&2
            exit 2
          }
          start=$((10#$start))
          end=$((10#$end))
          ((start <= end)) || {
            printf 'Start threshold must not exceed end threshold\n' >&2
            exit 2
          }

          current_start=$(read_percent_file "$start_path" "current start threshold")
          current_end=$(read_percent_file "$end_path" "current end threshold")
          ((current_start <= current_end)) || {
            printf 'Invalid current threshold pair: %s/%s\n' "$current_start" "$current_end" >&2
            exit 1
          }

          exec {start_write_fd}> "$start_path"
          exec {end_write_fd}> "$end_path"
          if ((start > current_end)); then
            printf '%s\n' "$end" >&"$end_write_fd"
            printf '%s\n' "$start" >&"$start_write_fd"
          else
            printf '%s\n' "$start" >&"$start_write_fd"
            printf '%s\n' "$end" >&"$end_write_fd"
          fi
          verify_pair "$start" "$end"
          ;;
      esac
    '';
  };
in
{
  options.mobile.oneplus8.chargeThreshold = {
    enable = lib.mkEnableOption "battery charge thresholds" // {
      default = true;
    };

    start = lib.mkOption {
      type = lib.types.ints.between 0 100;
      default = 75;
      description = "Battery percentage at or below which charging resumes.";
    };

    end = lib.mkOption {
      type = lib.types.ints.between 0 100;
      default = 80;
      description = "Battery percentage at or above which charging stops.";
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = cfg.start <= cfg.end;
        message = "mobile.oneplus8.chargeThreshold.start must not exceed end";
      }
    ];

    environment.systemPackages = [ chargeLimit ];

    # UPower's stock battery hwdb rule keys charge-limit defaults by DMI.
    # Device-tree phones have no DMI modalias, so publish the same standard
    # threshold metadata against the OnePlus 8 battery-supply identity.
    services.udev.extraHwdb = ''
      battery:bq27411-0::
       CHARGE_LIMIT=${toString cfg.start},${toString cfg.end}
    '';

    # UPower owns the persisted GNOME "Preserve Battery Health" choice. Type
    # `f` initializes only an absent state file, so a later GUI choice survives.
    systemd.tmpfiles.rules = [
      "f /var/lib/upower/charging-threshold-status 0640 root root - 1"
    ];

    systemd.services.instantnoodle-charge-threshold = {
      description = "Apply the OnePlus 8 battery charge threshold";
      wantedBy = [ "multi-user.target" ];
      after = [
        "systemd-modules-load.service"
        "systemd-tmpfiles-setup.service"
      ];
      before = [ "upower.service" ];
      script = ''
        state_file=/var/lib/upower/charging-threshold-status
        state=$(${pkgs.coreutils}/bin/cat "$state_file" 2>/dev/null || true)
        case "$state" in
          0)
            start=0
            end=100
            ;;
          1 | "")
            start=${toString cfg.start}
            end=${toString cfg.end}
            ;;
          *)
            echo "Invalid UPower charging-threshold state; retaining the protected default" >&2
            start=${toString cfg.start}
            end=${toString cfg.end}
            ;;
        esac

        for attempt in $(${pkgs.coreutils}/bin/seq 1 60); do
          if ${chargeLimit}/bin/instantnoodle-charge-limit apply "$start" "$end"; then
            exit 0
          fi
          ${pkgs.coreutils}/bin/sleep 1
        done
        exit 1
      '';
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        Restart = "on-failure";
        RestartSec = 10;
      };
    };
  };
}
