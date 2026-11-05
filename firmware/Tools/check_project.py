#!/usr/bin/env python3
"""Check portable IDE selection, generated OD/EDS and supplied core integrity."""
from pathlib import Path
import configparser
import hashlib
import json
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from xml.dom import minidom, Node

ROOT=Path(__file__).resolve().parents[1]

def check():
    provenance=json.loads((ROOT/'Docs/CORE_PROVENANCE.json').read_text())
    for item in provenance['files']:
        assert hashlib.sha256((ROOT/item['path']).read_bytes()).hexdigest()==item['sha256'],item['path']
    data=json.loads((ROOT/'Tools/build_inputs.json').read_text())
    for item in data['sources']+data['includes']: assert (ROOT/item).exists(),item
    assert not any(s.startswith('CANopenNode/example/') for s in data['sources'])
    assert data['sources'].count('Application/OD/OD.c')==1
    assert 'Middlewares/Third_Party/FatFs/src' in data['includes']
    # The shared PLL output must be enabled before the FDCAN peripheral starts.
    main=(ROOT/'Core/Src/main.c').read_text()
    assert 'RCC_PERIPHCLK_QSPI|RCC_PERIPHCLK_FDCAN|RCC_PERIPHCLK_SDMMC' in main
    storage=(ROOT/'Core/Src/a2_storage_board.c').read_text()
    assert '__HAL_RCC_PLL2CLKOUT_ENABLE' not in storage
    assert '__HAL_RCC_PLL2_DISABLE' not in storage
    conf=(ROOT/'Middlewares/Third_Party/FatFs/src/ffconf.h').read_text()
    for key,value in [('FF_USE_MKFS',0),('FF_FS_EXFAT',1),('FF_LBA64',1),('FF_USE_LFN',2),('FF_FS_REENTRANT',1)]:
        assert re.search(r'#define\s+'+key+r'\s+'+str(value)+r'\b',conf),key
    # CDT requires this processing instruction before the root element.
    header=minidom.parse(str(ROOT/'.cproject')).firstChild
    assert header.nodeType==Node.PROCESSING_INSTRUCTION_NODE
    assert header.target=='fileVersion' and header.data=='4.0.0'
    xml=ET.parse(ROOT/'.cproject')
    for config in xml.findall('.//configuration'):
        entries=config.find('sourceEntries')
        if entries is None:continue
        paths={entry.get('name'):entry for entry in entries}
        assert {'CANopenNode','CANopenNode_STM32','Core','Application'}<=paths.keys()
        assert 'example' in paths['CANopenNode'].get('excluding','').split('|')
        assert 'Tests' not in paths
    assert '${workspace_loc:/STM32-NANO}' not in (ROOT/'.cproject').read_text()
    generated=[ROOT/'Application/OD'/name for name in ['OD.c','OD.h','ASDA_A2_Master.eds']]
    before=[p.read_bytes() for p in generated]
    subprocess.run([sys.executable,str(ROOT/'Tools/generate_od.py')],check=True)
    assert before==[p.read_bytes() for p in generated],'Generated files are stale'
    source=generated[0].read_text()
    entries=re.findall(r'\{0x([0-9A-F]{4}), (0x[0-9A-F]+|[0-9]+), ODT_(VAR|ARR|REC),',source)
    cfg=configparser.ConfigParser(interpolation=None);cfg.optionxform=str
    cfg.read(generated[2]);section_names={s.lower():s for s in cfg.sections()}
    actual_indices={int(s,16) for s in cfg.sections() if re.fullmatch('[0-9A-Fa-f]{4}',s)}
    assert actual_indices=={int(i,16) for i,_,_ in entries}
    for index,count,kind in entries:
        if kind=='VAR': continue
        if kind=='ARR' or int(index,16)>=0x2100:
            subs=set(range(int(count,0)))
        else:
            body=re.search(r'\.o_'+index+r'_\w+ = \{(.*?)\n    \}',source,re.S)[1]
            subs={int(s,0) for s in re.findall(r'\.subIndex = ([0-9A-Fa-fx]+)',body)}
        eds_subs={int(m[1],16) for s in cfg.sections()
                  if (m:=re.fullmatch(index+r'sub([0-9A-Fa-f]+)',s,re.I))}
        assert eds_subs==subs,(index,eds_subs,subs)
        assert int(cfg[section_names[index.lower()]]['SubNumber'],0)==len(subs)
    print(f'PASS project metadata: {len(data["sources"])} sources, Debug/Release, deterministic OD/EDS, '
          f'{len(provenance["files"])} unchanged core files')

if __name__=='__main__':check()
