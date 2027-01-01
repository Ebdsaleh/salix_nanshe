"""Run against the generated resident registry linked to ExtensionAdapterMain."""
import os,sys,subprocess as sp,tempfile
from pathlib import Path
adapter=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as base:
    t=Path(base)
    root=t/'project space'
    root.mkdir()
    marker=t/'filter-ran'
    secret='R04_PRIVATE_SENTINEL'
    def git(*a):
        sp.run(['git','-c','user.name=Test','-c','user.email=t@example.invalid',*a],cwd=root,check=True,capture_output=True)
    def call(op,**fields):
        args=[adapter,'invoke','--id','git_workspace','--state',t/'state','--workspace',root,'--op',op]
        for k,v in fields.items(): args+=['--'+k,v]
        r=sp.run(args,capture_output=True,text=True,timeout=12,env=dict(os.environ,GIT_TRACE=str(t/'trace')))
        return r.returncode,r.stdout+r.stderr
    git('init','-q')
    (root/'a.txt').write_text('first\n')
    (root/'tree.cpp').write_text('int OrchardCount() {return 37;}\n')
    for name in ['.env','.ENV.local','credentials.json','id_rsa','prod.pem','server.pem','secrets.yaml']:
        (root/name).write_text(secret+'=sample\n')
    git('add','.')
    git('commit','-qm','base')
    (root/'.gitattributes').write_text('*.txt filter=x\n')
    (root/'a.txt').write_text('other\n')
    git('config','filter.x.clean',f'touch {marker}; cat')
    status=call('status')
    print('filter ran',marker.exists())
    fired=marker.exists()
    git('config','--remove-section','filter.x')
    rc,out=call('show',rev='HEAD')
    print('tracked sentinel exposed',secret in out)
    if len(sys.argv)>2 and sys.argv[2]=='baseline':
        assert fired and secret in out
        sys.exit()
    assert not fired and not marker.exists() and status[0]==0
    assert 'a.txt' in status[1]
    assert not rc and 'OrchardCount' in out and secret not in out,out
    assert not (t/'trace').exists()
    private=['.env','.ENV.local','credentials.json','id_rsa','prod.pem','server.pem','secrets.yaml']
    def identity():
        return sp.check_output(['git','rev-parse','HEAD'],cwd=root,text=True).strip()
    first=identity()
    def projected(op,output,rev='HEAD'):
        assert not any(name in output for name in private), 'sensitive filename surfaced'
        assert f'SOURCE git_workspace op={op} head={identity()}\n' in output,op
        scope='STATUS'
        if op=='log': scope='HISTORY'
        if op in ('show','diff'):
            scope=rev if rev in ('STAGED','WORKTREE') else 'COMMIT id='+(first if rev=='HEAD~1' else identity())
        assert 'SCOPE '+scope+'\n' in output,(scope,output)
    projected('show',out)
    assert 'REDACTED' in out
    (root/'server.pem').write_text(secret+'=next\n')
    (root/'tokens.key').write_text(secret+'=other\n')
    private.append('tokens.key')
    def good(op,needle,**kw):
        rc,out=call(op,**kw)
        assert not rc and needle in out and secret not in out,(op,out)
        projected(op,out,kw.get('rev','HEAD'))
        print('PASS',op,needle)
    def bad(op,**kw):
        rc,out=call(op,**kw)
        assert rc and secret not in out and 'status=ok' not in out,(op,out)
        print('PASS refused',op)
    good('status','a.txt')
    good('changes','REDACTED')
    good('identify','REDACTED')
    good('log','LOG')
    good('diff','a.txt',rev='WORKTREE')
    # Repository settings, includes, attributes and inherited Git variables have no authority.
    trap=t/'hook'
    trap.write_text('#!/bin/sh\ntouch '+str(marker)+'\n')
    trap.chmod(0o700)
    include=t/'settings'
    include.write_text('[filter "x"]\n  clean = '+str(trap)+'\n')
    git('config','include.path',str(include))
    git('config','core.fsmonitor',str(trap))
    git('config','diff.external',str(trap))
    git('config','diff.x.textconv',str(trap))
    (root/'.gitattributes').write_text('*.txt filter=x diff=x\n')
    os.environ['GIT_EXTERNAL_DIFF']=str(trap)
    good('status','a.txt')
    good('diff','a.txt',rev='WORKTREE')
    assert not marker.exists()
    del os.environ['GIT_EXTERNAL_DIFF']
    # Restore fixture metadata before using real Git to stage the next change.
    for section in ['include','diff.x','diff']:
        git('config','--remove-section',section)
    git('config','--unset','core.fsmonitor')
    os.environ['R04_FIXTURE_STOP']='1'
    bad('status')
    del os.environ['R04_FIXTURE_STOP']
    good('status','a.txt')
    git('mv','.env','public.cpp')
    git('add','a.txt','server.pem')
    good('diff','a.txt',rev='STAGED')
    git('commit','-qm','rename')
    good('show','public.cpp')
    good('show','OrchardCount',rev='HEAD~1')
    bad('show',rev='HEAD~99')
    bad('show',path='../outside')
    bad('show',path='.ENV.local')
    bad('show',path=':(glob)**')
    bad('show',path='prod.pem')
    git('gc','--quiet')
    good('show','OrchardCount',rev='HEAD~1')
    git('checkout','-q','--detach','HEAD')
    good('status','DETACHED yes')
    (root/'.git/objects/info/alternates').write_text(str(t))
    bad('status')
    (root/'.git/objects/info/alternates').unlink()
    idx=root/'.git/index'
    original=idx.read_bytes()
    idx.write_bytes(b'bad index')
    bad('diff',rev='WORKTREE')
    idx.unlink()
    idx.symlink_to(t/'unknown')
    bad('status')
    idx.unlink()
    idx.write_bytes(original)
    (root/'a.txt').write_text('x'*80000)
    bad('diff',rev='WORKTREE')
    (root/'.git').rename(t/'outside')
    (root/'.git').symlink_to(t/'outside')
    bad('status')
