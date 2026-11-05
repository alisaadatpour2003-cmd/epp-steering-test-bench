#!/usr/bin/env python3
"""Compile the real CANopenNode core, application OD and motion logic on host.

Requires Python 3 and GCC. The test CAN transport replaces only the HAL driver.
Firmware/RTOS integration still requires the separate ARM build and board test.
"""
from pathlib import Path
import json
import os
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]

def main():
    data=json.loads((ROOT/'Tools/build_inputs.json').read_text())
    sources=[s for s in data['sources'] if s.startswith('CANopenNode/')]
    sources+=['Application/OD/OD.c','Core/Src/asda_a2_cycle.c','Core/Src/asda_a2_profile.c',
              'Tests/host/test_can.c','Tests/host/test_native.c']
    with tempfile.TemporaryDirectory(prefix='a2-native-tests-') as temporary:
        binary=Path(temporary)/'test_native'
        command=[os.environ.get('CC','gcc'),'-std=c11','-O1','-g','-Wall','-Wextra','-Werror',
                 '-Wno-unused-parameter', # Optional features leave unused arguments in upstream C.
                 '-fsanitize=address,undefined','-fno-omit-frame-pointer']
        command+=['-I'+str(ROOT/i) for i in ['Tests/host','Core/Inc','Application/OD','CANopenNode']]
        command+=[str(ROOT/s) for s in sources]+['-lm','-o',str(binary)]
        subprocess.run(command,check=True)
        env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
        subprocess.run([str(binary)],check=True,env=env)

if __name__=='__main__':main()
