"""Request a retained ceiling; the matching kernel owns charging admission.

Author: Jean Lucas <jean@4ray.co>.
"""
import argparse
from contextlib import contextmanager
import errno
import json
import os
from pathlib import Path
import re
import stat
import struct


LIMITS = {'standard': 900000, 'higher': 1800000}
NODE = 'firmware/devicetree/base/soc@0/spmi@c440000/pmic@2/charger@1000'
MODULE = 'module/qcom_smbx'
SUPPLY = 'class/power_supply/pm8150b-charger'


class RequestError(RuntimeError):
    def __init__(self, message, result=None):
        super().__init__(message)
        self.result = result or {'state': 'failed', 'error': message}


def read_small(path, maximum):
    with path.open('rb') as stream:
        data = stream.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError(f'oversized attribute: {path.name}')
    return data


class Sysfs:
    def __init__(self, root=Path('/sys'), *, writer=os.write, higher_input_current=1800000):
        if higher_input_current not in (1800000, 3000000):
            raise ValueError('unsupported input-current profile')
        self.higher_input_current = higher_input_current
        self.root = Path(root).resolve()
        self.writer = writer
        self.supply = self.root / SUPPLY
        self.attribute = self.supply / 'input_current_limit'

    def present(self):
        return self.supply.exists()

    def assert_identity(self, expected_note):
        if not expected_note or len(expected_note) > 256:
            raise ValueError('missing or oversized expected module note')
        root = self.root
        compatible = read_small(root / 'firmware/devicetree/base/compatible', 1024)
        if not compatible.endswith(b'\0') or b'oneplus,instantnoodle' not in compatible.split(b'\0'):
            raise ValueError('unsupported device compatible')
        driver = root / 'bus/platform/drivers/qcom-smbx-charger'
        module = root / MODULE
        device = self.supply / 'device'
        if (device.joinpath('driver').resolve(strict=True) != driver.resolve(strict=True)
                or (driver / 'module').resolve(strict=True) != module.resolve(strict=True)
                or device.joinpath('of_node').resolve(strict=True) != (root / NODE).resolve(strict=True)):
            raise ValueError('charger owner or device-tree identity mismatch')
        if read_small(module / 'notes/.note.gnu.build-id', 256) != expected_note:
            raise ValueError('loaded charger module does not match selected module')
        for name in ['watchdog_afp', 'hold_balance', 'sleep_monitor']:
            if read_small(module / 'parameters' / name, 8).strip() not in (b'Y', b'1'):
                raise ValueError(f'required protection disabled: {name}')
        node = root / NODE
        for name, expected in [('input-current-limit-microamp', 900000),
                               ('qcom,active-charge-current-microamp', 1000000),
                               ('qcom,higher-input-current-microamp', self.higher_input_current),
                               ('qcom,higher-charge-current-microamp', 2000000)]:
            if read_small(node / name, 4) != struct.pack('>I', expected):
                raise ValueError(f'paired charging property mismatch: {name}')
        if read_small(node / 'io-channel-names', 64) != b'usbin_i\0usbin_v\0charging_skin\0':
            raise ValueError('charging IIO channel names mismatch')
        phandle = read_small(node.parent / 'adc@3100/phandle', 4)
        if len(phandle) != 4 or phandle == b'\0' * 4:
            raise ValueError('invalid PM8150B ADC identity')
        provider = struct.unpack('>I', phandle)[0]
        # These are the existing ADC5 USB_I, USB_V/16 and THM1/100K selectors.
        if read_small(node / 'io-channels', 24) != struct.pack('>6I', provider, 7, provider, 8, provider, 0x4d):
            raise ValueError('charging skin is not the qualified PM8150B input')

    @contextmanager
    def limit_fd(self):
        fd = os.open(self.attribute, os.O_WRONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
        try:
            yield fd
        finally:
            os.close(fd)

    def assert_fd(self, fd):
        opened, current = os.fstat(fd), self.attribute.stat(follow_symlinks=False)
        if not stat.S_ISREG(opened.st_mode) or (opened.st_dev, opened.st_ino) != (current.st_dev, current.st_ino):
            raise ValueError('charger attribute changed during request')

    def request(self, expected_note, limit, outcome):
        self.assert_identity(expected_note)
        with self.limit_fd() as fd:
            self.assert_identity(expected_note)
            self.assert_fd(fd)
            os.lseek(fd, 0, os.SEEK_SET)
            data = f'{limit}\n'.encode('ascii')
            outcome['write_attempted'] = True
            if self.writer(fd, data) != len(data):
                raise OSError(errno.EIO, 'incomplete ceiling request')
            self.assert_identity(expected_note)
            self.assert_fd(fd)
            raw = read_small(self.attribute, 32)
            if not re.fullmatch(rb'(0|[1-9][0-9]*)\n?', raw):
                raise ValueError('invalid effective current readback')
            effective = int(raw)
            if not 0 <= effective <= limit:
                raise ValueError('effective current exceeds requested ceiling')
            return effective


def apply_mode(sysfs, expected_note, mode):
    if mode not in LIMITS:
        raise RequestError('unsupported charging mode')
    limit = 900000 if mode == 'standard' else sysfs.higher_input_current
    if not expected_note or len(expected_note) > 256:
        raise RequestError('missing or oversized expected module note')
    if not sysfs.present():
        return {'state': 'absent', 'requested_ua': limit, 'effective_ua': None}
    outcome = {}
    try:
        effective = sysfs.request(expected_note, limit, outcome)
        return {'state': 'requested', 'requested_ua': limit, 'effective_ua': effective}
    except (OSError, ValueError) as error:
        compensation = {'state': 'not-needed'}
        busy = isinstance(error, OSError) and error.errno == errno.EBUSY
        if outcome.get('write_attempted') and busy:
            # Sleep may own the controller. Do not retry and do not claim that
            # a failed setter necessarily left its retained intent unchanged.
            compensation = {'state': 'deferred', 'reason': 'kernel-busy'}
        elif outcome.get('write_attempted'):
            try:
                sysfs.assert_identity(expected_note)
            except (OSError, ValueError):
                compensation = {'state': 'unavailable'}
            else:
                try:
                    effective = sysfs.request(expected_note, 900000, {})
                    compensation = {'state': 'requested', 'effective_ua': effective}
                except (OSError, ValueError) as lower_error:
                    compensation = {'state': 'failed', 'error': str(lower_error)}
        result = {'state': 'failed', 'requested_ua': limit, 'error': str(error),
                  'compensation': compensation}
        raise RequestError(str(error), result) from error


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=LIMITS)
    parser.add_argument('--note', type=Path, required=True)
    parser.add_argument('--higher-input-current', type=int, choices=(1800000, 3000000), default=1800000)
    args = parser.parse_args(argv)
    if (os.geteuid() != 0 or not Path(__file__).resolve().is_relative_to('/nix/store')
            or not args.note.resolve().is_relative_to('/nix/store')):
        parser.error('immutable root helper and immutable expected module note required')
    try:
        result = apply_mode(Sysfs(higher_input_current=args.higher_input_current), read_small(args.note, 256), args.mode)
    except (OSError, ValueError, RequestError) as error:
        result = error.result if isinstance(error, RequestError) else {'state': 'failed', 'error': str(error)}
        print(json.dumps(result, sort_keys=True, allow_nan=False), flush=True)
        return 1
    print(json.dumps(result, sort_keys=True, allow_nan=False), flush=True)
    return 0 if result['state'] == 'requested' else 77


if __name__ == '__main__':
    raise SystemExit(main())
