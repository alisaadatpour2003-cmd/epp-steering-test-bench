#!/usr/bin/env python3
from pathlib import Path
import os,subprocess,tempfile
r=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='a2-1khz-long-') as t:
 b=Path(t)/'test'
 subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-O1','-Wall','-Wextra','-Werror',
  '-fsanitize=address,undefined','-I'+str(r/'Core/Inc'),str(r/'Tests/test_1khz_long.c'),
  str(r/'Core/Src/asda_a2_cycle.c'),str(r/'Core/Src/asda_a2_profile.c'),'-lm','-o',str(b)],check=True)
 env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
 subprocess.run([str(b)],check=True,env=env)
