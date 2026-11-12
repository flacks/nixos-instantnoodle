"""Exercise actual DWC PCI config transactions. Jean Lucas <jean@4ray.co>."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


def function(source, name, optional=False):
    m = re.search(r'(?m)^(?:static\s+)?(?:inline\s+)?(?:void\s+__iomem\s*\*|int\s+|bool\s+)'
                  + re.escape(name) + r'\([^;]*?\)\n\{', source)
    if not m:
        if optional:
            return ''
        raise ValueError(f'missing function: {name}')
    return source[m.start():source.index('\n}', m.start()) + 2]


def extract(source, pci, phase):
    names = ('dw_pcie_other_conf_map_bus', 'dw_pcie_rd_other_conf',
             'dw_pcie_wr_other_conf', 'dw_pcie_own_conf_map_bus',
             'dw_pcie_rd_own_conf', 'dw_pcie_wr_own_conf',
             'dw_pcie_config_bus_valid',
             'dw_pcie_config_quiesce', 'dw_pcie_config_restore')
    code = '\n'.join(function(pci, n) for n in
                     ('pci_generic_config_read', 'pci_generic_config_write'))
    code += '\n' + '\n'.join(function(source, n, optional=True) for n in names)
    for name in ('dw_pcie_ops', 'dw_child_pcie_ops'):
        code += '\n' + re.search(r'static struct pci_ops ' + name + r' = \{.*?\n\};',
                                 source, re.S)[0]
    have_pair = 'int dw_pcie_config_quiesce(' in code
    return (f'#define HAVE_PAIR {int(have_pair)}\n#define TEST_ALL {int(phase == "all")}\n'
            + Path(__file__).with_suffix('.c').read_text().replace('/* ACTUAL C */', code))


def run(code, out):
    out.mkdir(parents=True, exist_ok=True)
    c, exe = out / 'test.c', out / 'test'
    c.write_text(code)
    cmd = [os.environ.get('CC', 'cc'), '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
           '-Werror', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
           '-fno-pie', '-no-pie', '-pthread', str(c), '-o', str(exe)]
    compiled = subprocess.run(cmd, text=True, capture_output=True)
    (out / 'compile.log').write_text(compiled.stdout + compiled.stderr)
    if compiled.returncode:
        raise RuntimeError(compiled.stdout + compiled.stderr)
    result = subprocess.run([str(exe)], text=True, capture_output=True, timeout=25)
    (out / 'test.log').write_text(result.stdout + result.stderr)
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--pci-source', required=True, type=Path)
    p.add_argument('--phase', choices=('accesses', 'all'), default='all')
    p.add_argument('--output', type=Path)
    p.add_argument('--mutations', action='store_true')
    a = p.parse_args()
    host = (a.source / 'drivers/pci/controller/dwc/pcie-designware-host.c').read_text()
    pci = a.pci_source.read_text()
    with tempfile.TemporaryDirectory(prefix='dwc-config-') as tmp:
        out = a.output or Path(tmp)
        result = run(extract(host, pci, a.phase), out)
        print(result.stdout + result.stderr, end='')
        if result.returncode:
            raise SystemExit(result.returncode)
        if a.phase == 'all':
            header = (a.source / 'drivers/pci/controller/dwc/pcie-designware.h').read_text()
            stubs = header.split('#ifdef CONFIG_PCIE_DW_HOST', 1)[1].split('#else', 1)[1]
            code = '#include <errno.h>\nstruct dw_pcie_rp { int unused; };\n'
            for name in ('dw_pcie_config_quiesce', 'dw_pcie_config_restore'):
                code += function(stubs, name).replace('{', '{\n (void)pp;', 1) + '\n'
            code += 'int main(void) { struct dw_pcie_rp p; return dw_pcie_config_quiesce(&p) != -EOPNOTSUPP || dw_pcie_config_restore(&p) != -EOPNOTSUPP; }\n'
            run(code, out / 'host-disabled').check_returncode()
            print('PASS: host-disabled header stubs')
        if a.mutations:
            report = []
            mutations = []
            for name in ('dw_pcie_rd_own_conf', 'dw_pcie_wr_own_conf',
                         'dw_pcie_rd_other_conf', 'dw_pcie_wr_other_conf'):
                orig = function(host, name)
                assert 'if (pp->cfg_quiesced)' in orig
                mutations.append((name + '-open', host.replace(orig, orig.replace(
                    'if (pp->cfg_quiesced)', 'if (false)'))))
                # Releasing the lock before the generic transaction leaves map+MMIO exposed.
                lock = '\traw_spin_lock_irqsave(&pp->cfg_lock, flags);'
                unlock = '\traw_spin_unlock_irqrestore(&pp->cfg_lock, flags);'
                assert orig.count(lock) == orig.count(unlock) == 1
                changed = orig.replace(unlock, '').replace(lock, lock + '\n' + unlock)
                mutations.append((name + '-early-unlock', host.replace(orig, changed)))
            orig = function(host, 'dw_pcie_config_bus_valid')
            mutations.append(('skip-child-validation', host.replace(orig,
                orig.replace('if (!dw_pcie_config_bus_valid(child, pp))',
                             'if (false && !dw_pcie_config_bus_valid(child, pp))'))))
            for name, altered in mutations:
                result = run(extract(altered, pci, a.phase), out / name)
                log = result.stdout + result.stderr
                assert result.returncode == 1 and 'expected' in log, (name, result.returncode, log)
                report.append({'mutation': name, 'exit': result.returncode, 'observed': log.strip()})
            (out / 'mutations.json').write_text(json.dumps(report, indent=2) + '\n')
            print(f'PASS: {len(report)} semantic mutation controls')


if __name__ == '__main__':
    main()
