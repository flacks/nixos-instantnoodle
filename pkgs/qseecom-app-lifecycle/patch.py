#!/usr/bin/env python3
"""Install the opt-in checked lifecycle extension into the exact kernel tree."""
from pathlib import Path
import shutil
import sys


def patch(source, files):
    path = source / 'drivers/firmware/qcom/qcom_scm.c'
    text = path.read_text()
    changes = {
        'static DEFINE_MUTEX(qcom_scm_qseecom_call_lock);':
        'static DEFINE_MUTEX(qcom_scm_qseecom_call_lock);\n'
        'static bool qcom_scm_qseecom_quarantined;',
        'lockdep_assert_held(&qcom_scm_qseecom_call_lock);':
        'lockdep_assert_held(&qcom_scm_qseecom_call_lock);\n\n'
        '\tif (qcom_scm_qseecom_quarantined)\n\t\treturn -EHOSTDOWN;',
        '/**\n * qcom_scm_qseecom_call() - Perform a QSEECOM SCM call.':
        '#include "qseecom_lifecycle.c"\n\n'
        '/**\n * qcom_scm_qseecom_call() - Perform a QSEECOM SCM call.',
    }
    for old, new in changes.items():
        if text.count(old) != 1:
            raise ValueError('Kernel source does not match the reviewed SCM boundary')
        text = text.replace(old, new, 1)
    path.write_text(text)
    shutil.copyfile(files / 'lifecycle.c', source / 'drivers/firmware/qcom/qseecom_lifecycle.c')
    shutil.copyfile(files / 'lifecycle.h', source / 'include/linux/firmware/qcom/qcom_qseecom_lifecycle.h')


if __name__ == '__main__':
    patch(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).parent)
