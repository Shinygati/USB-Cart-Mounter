#!/usr/bin/env python3
"""Export the compatibility delta and headers without writing a full FS KIP."""
import sys,struct,json,hashlib,subprocess
from pathlib import Path
import argparse,os,zlib
R=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description="Developer tool: export a new FS delta, never a full KIP. Normal release builds use the checked-in delta.")
parser.add_argument('--fs',required=True,type=Path)
parser.add_argument('--emummc',required=True,type=Path)
parser.add_argument('--out',required=True,type=Path)
parser.add_argument('--devkitpro',type=Path,default=Path(os.environ.get('DEVKITPRO','C:/devkitPro' if os.name=='nt' else '/opt/devkitpro')))
args=parser.parse_args();W=args.out.resolve();W.mkdir(parents=True,exist_ok=True)
sys.path.insert(0,str(R/'fs_hook'));import build_payload as b
from kip_tool import Kip
h=lambda x:hashlib.sha256(x).hexdigest()
source=Kip(args.fs.read_bytes()).plain()
profile=b.check_source(Kip(source),b.find_profile(Kip(source)))
firmware=profile.firmware.replace('-exfat',' exFAT')
expected=profile.data.get('source_sha256','3242ebce2eac258bd35cac7bc111bac665cb0c6e07f680a4fe5fccf9b11d6936')
if h(source)!=expected: raise ValueError('Original FS fingerprint mismatch')
text=Kip(source).data[0]
module=args.emummc.read_bytes()
is236=profile.firmware=='23.6.0-exfat'
# 23.6.0 uses the pinned source-built module; its hash varies with compiler/build path.
# The normal build records the module's hash independently; this delta binds its geometry.
if not is236 and h(module)!='a0154fcbd43dad6ef5d076e5565ed4a8216686aeab89b3107878f33d33a63d22':
    raise ValueError('Requires the unchanged official hekate 6.5.5 emummc.kipm')
E=len(module)-0x80;P=0x10000;T=P+E
if E!=(0x5a000 if is236 else 0x56000): raise ValueError('Unexpected emuMMC module size')
b.PREFIX_SIZE=T
out=W/'payload';out.mkdir(exist_ok=True)
result,report=b.build(Path('in-memory'),out,args.devkitpro,'virtual',source_bytes=source,write_kip=False)
kip=Kip(result)
if any(kip.data[0][P:T]): raise ValueError('Payload exceeds its own prefix reservation')
bridge_at=T+len(text)
ld=out/'bridge.ld';ld.write_text(f'OUTPUT_ARCH(aarch64)\nSECTIONS {{ . = {bridge_at}; .bridge : {{ *(.text.bridge) }} /DISCARD/ : {{ *(.comment*) *(.note*) }} }}\n__usbcart_base = 0; __emummc_entry = {P}; __usbcart_resume = 4;')
extension='.exe' if os.name=='nt' else ''
cc=str(args.devkitpro/('devkitA64/bin/aarch64-none-elf-gcc'+extension));oc=str(args.devkitpro/('devkitA64/bin/aarch64-none-elf-objcopy'+extension))
subprocess.run([cc,'-c',str(R/'bootloader/compat/emummc_bridge.S'),'-o',str(out/'bridge.o')],check=True)
subprocess.run([cc,'-nostdlib','-Wl,--build-id=none','-T',str(ld),str(out/'bridge.o'),'-o',str(out/'bridge.elf')],check=True)
subprocess.run([oc,'-O','binary','--only-section=.bridge',str(out/'bridge.elf'),str(out/'bridge.bin')],check=True)
bridge=(out/'bridge.bin').read_bytes();symbols=b.elf_symbols(out/'bridge.elf')
text_size=(len(text)+0xfff)&~0xfff
if len(bridge)>text_size-len(text): raise ValueError('Startup bridge exceeds FS text padding')
newtext=kip.data[0]+bridge+bytes(text_size-len(text)-len(bridge))
header=bytearray(kip.header);struct.pack_into('<II',header,0x24,len(newtext),len(newtext))
target=bytes(header)+newtext+kip.data[1]+kip.data[2]
meta=dict(source_sha256=h(source),source_size=len(source),target_sha256=h(target),target_size=len(target),firmware=firmware,format=1)
# Same copy/literal format as Core.CreatePatch; unchanged FS data is copied from
# the user's dump. No full FS image is written or added to the release.
blocks={}
for i in range(0,len(source)-15,16):
    key=source[i:i+8];positions=blocks.setdefault(key,[])
    if len(positions)<8:positions.append(i)
ops=bytearray();at=literal=0
while at<len(target):
    best=best_at=0
    for pos in blocks.get(target[at:at+8],[]) if at<=len(target)-16 else []:
        length=8
        while pos+length+16<=len(source) and at+length+16<=len(target) and source[pos+length:pos+length+16]==target[at+length:at+length+16]:length+=16
        while pos+length<len(source) and at+length<len(target) and source[pos+length]==target[at+length]:length+=1
        if length>best:best,best_at=length,pos
    if best>=16:
        if at>literal:ops+=b'\x01'+struct.pack('<I',at-literal)+target[literal:at]
        ops+=b'\x00'+struct.pack('<II',best_at,best);at+=best;literal=at
    else:at+=1
if at>literal:ops+=b'\x01'+struct.pack('<I',at-literal)+target[literal:at]
label=firmware.encode('ascii');compressed=zlib.compressobj(9,zlib.DEFLATED,-15)
patch=b'USBCPAT1'+bytes([len(label)])+label+struct.pack('<I',len(source))+hashlib.sha256(source).digest()+struct.pack('<I',len(target))+hashlib.sha256(target).digest()+compressed.compress(ops)+compressed.flush()
(W/'release.ucpatch').write_bytes(patch)
meta['patch_sha256']=h((W/'release.ucpatch').read_bytes());(W/'release.json').write_text(json.dumps(meta,indent=2)+'\n')
layout=dict(prefix_size=P,module_size=E,total_prefix=T,bridge_enter=symbols['usbcart_emummc_enter'],bridge_resume=symbols['usbcart_emummc_resume'],native_entry_branch=report['native_entry_branch'],target_hash=h(target),module_hash=h(module),source_hash=h(source),target_size=len(target))
(W/'layout.json').write_text(json.dumps(layout,indent=2)+'\n')
# Bind the bootloader's full-hash allowlist and bridge geometry to this delta.
values={'USBCART_KIP_SIZE':len(target),'USBCART_PREFIX_SIZE':P,'USBCART_EMUMMC_SIZE':E,'USBCART_FS_BASE':T,'USBCART_BRIDGE_ENTER':layout['bridge_enter'],'USBCART_BRIDGE_RESUME':layout['bridge_resume'],'USBCART_ENTRY_BRANCH':layout['native_entry_branch']}
lines=['/* Generated by bootloader/compat/export_release.py. */','#pragma once']
lines += [f'#define {name} 0x{value:x}' for name,value in values.items()]
for name,value in [('usbcart_kip_hash',h(target)),('usbcart_emummc_hash',h(module))]:
    lines.append('static const u8 '+name+'[32] = {'+','.join('0x'+value[i:i+2] for i in range(0,64,2))+'};')
if is236:
    lines=[line.replace('USBCART_','USBCART236_').replace('usbcart_kip_hash','usbcart236_kip_hash').replace('usbcart_emummc_hash','usbcart236_emummc_hash') for line in lines]
(W/'usbcart_layout.h').write_text('\n'.join(lines)+'\n')
print(json.dumps(layout,indent=2));print('Delta exported; no FS KIP generated.')
