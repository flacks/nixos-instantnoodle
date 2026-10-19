"""Exercise real MBI callbacks through the kernel's IRQ wake dispatch."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile


def function(text, name):
    start = text.index(name + '(')
    start = text.rfind('\n', 0, start) + 1
    brace = text.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


root = Path(sys.argv[1])
mbi = (root / 'drivers/irqchip/irq-gic-v3-mbi.c').read_text()
start = mbi.index('static struct irq_chip mbi_irq_chip = {')
end = mbi.index('\n};', start) + len('\n};')
pieces = [
    function((root / 'kernel/irq/chip.c').read_text(), 'irq_chip_set_wake_parent'),
    mbi[start:end],
    function(mbi, 'mbi_init_dev_msi_info'),
    function((root / 'kernel/irq/manage.c').read_text(), 'set_irq_wake_real'),
]
test = Path(__file__).with_suffix('.c').read_text()
test = test.replace('/* KERNEL_CALLBACKS */', '\n\n'.join(pieces))
with tempfile.TemporaryDirectory() as temporary:
    source = Path(temporary) / 'wake.c'
    executable = Path(temporary) / 'wake'
    source.write_text(test)
    subprocess.run([*shlex.split(os.environ.get('CC', 'cc')), '-std=c11',
                    '-Wall', '-Wextra', '-Werror', str(source), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
