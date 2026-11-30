import importlib.util, tempfile, json, hashlib
from pathlib import Path
p=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('separation_audit',p/'ps5_guest_content_guard.py');mod=importlib.util.module_from_spec(spec);spec.loader.exec_module(mod)
h=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
with tempfile.TemporaryDirectory() as raw:
 d=Path(raw); elf=d/'a.elf'; elf.write_bytes(b'elf'); boot=d/'eboot.bin';boot.write_bytes(b'boot');link=d/'link.json';final=d/'final.json'
 token='build'; r={'fully_linked':True,'output':{'sha256':h(elf)},'application_build_identity':{'token':token},'command':['linker',r'C:\generated\recomp_0000.o']};link.write_text(json.dumps(r))
 f={'input':{'path':str(elf),'sha256':h(elf)},'self':{'path':str(boot),'sha256':h(boot)},'link_receipt':{'path':str(link),'sha256':h(link)},'build_identity':{'token':token}};final.write_text(json.dumps(f))
 assert mod.audit(final)['status']=='EMBEDDED_LIFT_DETECTED'
 r['command']=['linker',r'C:\safe\renamed.o'];link.write_text(json.dumps(r));f['link_receipt']['sha256']=h(link);final.write_text(json.dumps(f))
 assert mod.audit(final)['status']=='UNKNOWN_NOT_CLEARED'
 boot.write_bytes(b'bad')
 try:mod.audit(final)
 except ValueError:pass
 else:raise AssertionError('tampered eboot accepted')
print('PASS embedded, unknown-not-clear, tampered artifact rejection')
