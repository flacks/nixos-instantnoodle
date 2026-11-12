"""Compile actual DWC/IRQ C with mocked hardware. Jean Lucas <jean@4ray.co>."""
import argparse
import os
import json
from pathlib import Path
import re
import subprocess
import tempfile


def function(text, name, optional=False):
    match = re.search(r'(?m)^(?:static\s+)?(?:inline\s+)?(?:void|u32|int)\s+'
                      + re.escape(name) + r'\([^;]*?\)\n\{', text)
    if match is None:
        if optional:
            return ''
        raise ValueError(f'missing definition: {name}')
    return text[match.start():text.index('\n}', match.start()) + 2]


p = argparse.ArgumentParser(description=__doc__)
p.add_argument('source', type=Path)
p.add_argument('--phase', choices=('accesses', 'lifecycle', 'all'), default='all')
p.add_argument('--output', type=Path)
p.add_argument('--mutations', action='store_true')
a = p.parse_args()
host = (a.source / 'drivers/pci/controller/dwc/pcie-designware-host.c').read_text()
chip = (a.source / 'kernel/irq/chip.c').read_text()
manage = (a.source / 'kernel/irq/manage.c').read_text()
irq_core = '\n'.join(function(chip, name) for name in
                     ('mask_irq', '__irq_disable', 'irq_disable'))
irq_core += '\n' + function(manage, '__disable_irq')
irq_core += '\n' + function(manage, 'disable_irq')
chained = (a.source / 'include/linux/irqchip/chained_irq.h').read_text()
irq_core += '\n' + function(chained, 'chained_irq_enter')
irq_core += '\n' + function(chained, 'chained_irq_exit')
def extracted(host):
    body = function(host, 'dw_pcie_msi_status', optional=True)
    for name in ('dw_handle_msi_irq', 'dw_chained_msi_isr', 'dw_pci_bottom_mask',
                 'dw_pci_bottom_unmask', 'dw_pci_bottom_ack'):
        body += '\n' + function(host, name)
    pair = '\n'.join(function(host, name, optional=True) for name in
                     ('dw_pcie_msi_quiesce', 'dw_pcie_msi_restore'))
    have_pair = bool(pair.strip())
    if have_pair:
        assert 'dw_pcie_msi_quiesce(' in pair and 'dw_pcie_msi_restore(' in pair
    defines = f'#define HAVE_PAIR {int(have_pair)}\n#define TEST_LIFECYCLE {int(a.phase != "accesses")}\n'
    template = Path(__file__).with_suffix('.c').read_text()
    return defines + template.replace('/* ACTUAL FUNCTIONS */', body + '\n' + pair)


def compile_run(code, out, irq_source=irq_core, extra=()):
    out.mkdir(parents=True, exist_ok=True)
    c_file, binary = out / 'test.c', out / 'test'
    c_file.write_text(code.replace('/* ACTUAL IRQ CORE */', irq_source))
    command = [os.environ.get('CC', 'cc'), '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
               '-Werror', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
               '-fno-pie', '-no-pie', '-pthread', *extra, str(c_file), '-o', str(binary)]
    built = subprocess.run(command, text=True, capture_output=True)
    (out / 'compile.log').write_text(built.stdout + built.stderr)
    if built.returncode:
        print(built.stdout + built.stderr, end='')
        built.check_returncode()
    result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=20)
    (out / 'test.log').write_text(result.stdout + result.stderr)
    return result


def changed_function(source, name, old, new):
    original = function(source, name)
    assert old in original
    return source.replace(original, original.replace(old, new))


with tempfile.TemporaryDirectory(prefix='dwc-msi-') as tmp:
    out = a.output or Path(tmp)
    result = compile_run(extracted(host), out)
    print(result.stdout + result.stderr, end='')
    if result.returncode:
        raise SystemExit(result.returncode)
    if a.phase == 'all':
        header = (a.source / 'drivers/pci/controller/dwc/pcie-designware.h').read_text()
        host_section = header.split('#ifdef CONFIG_PCIE_DW_HOST', 1)[1].split('#else', 1)[1]
        stub_code = '#include <errno.h>\nstruct dw_pcie_rp { int unused; };\n'
        for name in ('dw_pcie_msi_quiesce', 'dw_pcie_msi_restore'):
            stub_code += function(host_section, name) + '\n'
        stub_code += 'int main(void) { struct dw_pcie_rp p; return dw_pcie_msi_quiesce(&p) != -EOPNOTSUPP || dw_pcie_msi_restore(&p) != -EOPNOTSUPP; }\n'
        stub = compile_run(stub_code, out / 'host-disabled', extra=('-Wno-unused-parameter',))
        stub.check_returncode()
        print('PASS: actual host-disabled header stubs reject both operations')
    if a.mutations:
        assert a.phase == 'all'
        cases = []
        for name, gate, replacement, assertion in (
            ('dw_pcie_msi_status', 'if (pp->msi_quiesced)', 'if (false)', 'reads:'),
            ('dw_pci_bottom_unmask', 'if (!pp->msi_quiesced)', 'if (true)', 'writes:'),
            ('dw_pci_bottom_mask', 'if (!pp->msi_quiesced)', 'if (true)', 'writes:'),
            ('dw_pci_bottom_ack', 'if (pp->msi_quiesced)', 'if (false)', 'writes:'),
            ('dw_pcie_msi_status', 'guard(raw_spinlock_irqsave)(&pp->lock);', '(void)pp;', 'lock_depth:'),
            ('dw_pcie_msi_quiesce', 'irq_set_status_flags(pp->msi_irq[ctrl], IRQ_DISABLE_UNLAZY);', '(void)pp;', 'd->physical_masked:'),
            ('dw_pcie_msi_quiesce', '!chip->irq_eoi || ', '', 'dw_pcie_msi_quiesce(&p->pp):'),
            ('dw_pcie_msi_restore', 'pp->irq_mask[ctrl]);', '~0U);', 'hardware_mask[i]:'),
        ):
            cases.append((f'{name}-{len(cases)}', changed_function(host, name, gate, replacement), irq_core, assertion))
        broken_core = irq_core.replace('synchronize_irq(irq);', 'if (0) synchronize_irq(irq);')
        cases.append(('no-drain', host, broken_core, 'synchronizes:'))
        restore = function(host, 'dw_pcie_msi_restore')
        enable = '\tfor (ctrl = 0; ctrl < num_ctrls; ctrl++)\n\t\tif (pp->msi_irq[ctrl] > 0)\n\t\t\tenable_irq(pp->msi_irq[ctrl]);'
        assert restore.count(enable) == 1
        early = '\tif (!READ_ONCE(pp->msi_quiesced))\n\t\treturn -EINVAL;\n' + enable
        broken = restore.replace(enable, '').replace('\tmight_sleep();', '\tmight_sleep();\n' + early)
        cases.append(('early-enable', host.replace(restore, broken), irq_core, 'pp->msi_quiesced:'))
        report = []
        for name, altered, irq, assertion in cases:
            result = compile_run(extracted(altered), out / name, irq)
            log = result.stdout + result.stderr
            assert result.returncode == 1 and assertion in log and 'expected' in log, (name, result.returncode, log)
            report.append({'mutation': name, 'exit': result.returncode, 'observed': log.strip()})
        (out / 'mutations.json').write_text(json.dumps(report, indent=2) + '\n')
        print(f'PASS: {len(report)} behavioral mutation controls rejected')
