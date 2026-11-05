#!/usr/bin/env python3
"""Build the exact supplied CubeIDE source selection with GNU Arm GCC.

Usage: python3 Tools/build_firmware.py [--prefix /path/arm-none-eabi-]
The IDE project remains the main development entry point. This portable build
does not depend on the original PC's absolute workspace paths.
"""
from pathlib import Path
import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix',default=os.environ.get('CROSS_COMPILE','arm-none-eabi-'))
    parser.add_argument('--newlib',type=Path,help='Optional relocatable Debian newlib directory')
    parser.add_argument('--jobs',type=int,default=min(8,os.cpu_count() or 2))
    parser.add_argument('--define',action='append',default=[],help='Extra preprocessor definition, e.g. A2_ENABLE_MOVE_TEST=1')
    parser.add_argument('--output',type=Path,default=ROOT/'Build-native')
    args=parser.parse_args()
    compiler=args.prefix+'gcc'
    if not shutil.which(compiler):parser.error('GNU Arm compiler not found: '+compiler)
    data=json.loads((ROOT/'Tools/build_inputs.json').read_text())
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    cpu=['-mcpu=cortex-m7','-mfpu=fpv5-d16','-mfloat-abi=hard','-mthumb']
    flags=cpu+['-std=gnu11','-Og','-g3','-ffunction-sections','-fdata-sections',
               '-Wall','-fstack-usage']+['-D'+d for d in data['defines']]
    flags+=['-I'+str(ROOT/i) for i in data['includes']]
    flags+=['-D'+d for d in args.define]
    link_extra=[]
    if args.newlib:
        # Debian packages use alternatives symlinks; allow a private extraction
        # without installing anything in /usr or changing system alternatives.
        newlib=args.newlib.resolve()
        gcc_headers=subprocess.check_output([compiler,'-print-file-name=include'],text=True).strip()
        # Compiler intrinsics (notably C11 stdatomic) must precede newlib.
        flags+=['-isystem',gcc_headers,'-isystem',str(newlib.parents[2]/'include/newlib')]
        link_extra=['-L'+str(newlib/'thumb/v7e-m+dp/hard'),'-L'+str(newlib),
                    '-B'+str(newlib/'thumb/v7e-m+dp/hard')+'/', '-B'+str(newlib)+'/']
    outputs=[]
    def compile_one(source):
        target=out/(source+'.o');target.parent.mkdir(parents=True,exist_ok=True)
        cmd=[compiler]+flags+['-c',str(ROOT/source),'-o',str(target)]
        result=subprocess.run(cmd,text=True,capture_output=True)
        if result.returncode:raise RuntimeError(source+'\n'+result.stdout+result.stderr)
        return target,result.stderr
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for target,warnings in pool.map(compile_one,data['sources']):
            outputs.append(target)
            if warnings:print(warnings,end='')
    elf=out/'STM32-nano_CANopenNode_FreeRTOS.elf'
    command=[compiler]+cpu+link_extra+['-o',str(elf)]+[str(o) for o in outputs]+[
        '-T'+str(ROOT/'STM32H743IITX_FLASH.ld'),'--specs=nosys.specs','--specs=nano.specs',
        '-Wl,-Map='+str(out/'firmware.map'),'-Wl,--gc-sections','-Wl,--print-memory-usage',
        '-static','-Wl,--start-group','-lc','-lm','-Wl,--end-group']
    subprocess.run(command,check=True)
    subprocess.run([args.prefix+'size',str(elf)],check=True)
    for format,extension in [('ihex','hex'),('binary','bin')]:
        subprocess.run([args.prefix+'objcopy','-O',format,str(elf),str(elf.with_suffix('.'+extension))],check=True)
    print('PASS: '+str(len(outputs))+' sources compiled and linked. '+str(elf))


if __name__=='__main__':main()
