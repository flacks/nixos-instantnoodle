"""Run actual Qcom init/PM and PCI classification functions with bounded peers."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def function(source, name):
    index = source.index(name + '(')
    start = source.rfind('\n', 0, index) + 1
    return source[start:source.index('\n}', index)+2]


root = Path(sys.argv[1])
qcom = (root/'drivers/pci/controller/dwc/pcie-qcom.c').read_text()
core = (root/'drivers/pci/pci.c').read_text()
probe = (root/'drivers/pci/probe.c').read_text()
names = ('qcom_pcie_wifi_root_d3_test', 'qcom_pcie_wifi_root_d3_prepare',
         'qcom_pcie_host_init', 'qcom_pcie_fast_link_on',
         'qcom_pcie_suspend_noirq', 'qcom_pcie_resume_noirq')
code = '\n\n'.join(function(qcom,n) for n in names if n+'(' in qcom)
code += '\n\n'+function(probe,'set_pcie_hotplug_bridge')
code += '\n\n'+function(core,'pci_bridge_d3_possible')
fixture = Path(__file__).with_suffix('.c').read_text().replace('/* ACTUAL FUNCTIONS */',code)
parent = os.environ.get('NIX_BUILD_TOP')
with tempfile.TemporaryDirectory(prefix='wifi-root-d3-',dir=parent) as tmp:
    c,exe = Path(tmp)/'fixture.c',Path(tmp)/'fixture'
    c.write_text(fixture)
    subprocess.run([os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe),*sys.argv[2:]],check=True,timeout=10)
