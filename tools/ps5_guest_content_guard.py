#!/usr/bin/env python3
"""Evidence check, not a certification that an EBOOT is free of game content."""
import argparse, hashlib, json, re
from pathlib import Path, PureWindowsPath

GUEST = re.compile(r'^recomp_(?:[0-9]{4}|dispatch)\.o$', re.I)

def sha(path):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()

def check_record(value):
    p=Path(value['path'])
    if not p.is_file() or sha(p).lower()!=value['sha256'].lower():
        raise ValueError('missing or mismatched artifact: '+str(p))
    if 'bytes' in value and p.stat().st_size != value['bytes']:
        raise ValueError('size mismatch: '+str(p))
    return p

def audit(finalization):
    fp=Path(finalization)
    final=json.loads(fp.read_text(encoding='utf-8-sig'))
    elf=check_record(final['input']); eboot=check_record(final['self'])
    link_path=check_record(final['link_receipt'])
    link=json.loads(link_path.read_text(encoding='utf-8-sig'))
    if not link.get('fully_linked') or link['output']['sha256'].lower()!=sha(elf):
        raise ValueError('link receipt does not prove matching fully linked ELF')
    token=final['build_identity']['token']
    if link['application_build_identity']['token']!=token:
        raise ValueError('build identity mismatch')
    command=link.get('command')
    if not isinstance(command,list) or not command: raise ValueError('missing link command')
    matched=[s for s in command if isinstance(s,str) and GUEST.fullmatch(PureWindowsPath(s).name)]
    result={
      'status':'EMBEDDED_LIFT_DETECTED' if matched else 'UNKNOWN_NOT_CLEARED',
      'eboot_sha256':sha(eboot),'elf_sha256':sha(elf),'build_token':token,
      'link_receipt_sha256':sha(link_path),'guest_link_inputs':matched,
      'meaning':'Matched direct guest object link inputs show embedded game-derived compiled code.' if matched else 'No known direct guest object names found; archives, renamed objects, embedded bytes and permissions have not been ruled out.',
      'scope':'Checks local receipt hashes and known object names only. Does not establish redistribution rights, runtime behavior, or detect all embedded content.'}
    return result

def main():
    p=argparse.ArgumentParser(); p.add_argument('finalization'); p.add_argument('--output',required=True); a=p.parse_args()
    try: result=audit(a.finalization)
    except (KeyError,ValueError,OSError,json.JSONDecodeError) as e:
        result={'status':'INVALID_OR_UNVERIFIABLE','error':str(e),'scope':'No distribution clearance.'}
    Path(a.output).write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status']); return 2 if result['status']=='INVALID_OR_UNVERIFIABLE' else 1
if __name__=='__main__': raise SystemExit(main())
