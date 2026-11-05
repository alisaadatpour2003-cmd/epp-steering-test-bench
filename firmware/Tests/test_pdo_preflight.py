#!/usr/bin/env python3
"""Exercise the actual portable PDO repair implementation with a strict SDO peer."""
from pathlib import Path
import os,subprocess,tempfile
r=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='a2-pdo-preflight-') as t:
 b=Path(t)/'pdo-test'
 subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-Wall','-Wextra','-Werror',
  '-fsanitize=address,undefined','-I'+str(r/'Core/Inc'),str(r/'Tests/test_pdo_preflight.c'),
  str(r/'Core/Src/asda_a2_pdo.c'),'-o',str(b)],check=True)
 env=os.environ.copy();env['ASAN_OPTIONS']='detect_leaks=0'
 subprocess.run([str(b)],check=True,env=env)
