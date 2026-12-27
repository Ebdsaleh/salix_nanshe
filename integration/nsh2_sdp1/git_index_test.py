"""Same clock-second, same-length edits. All repositories share one delayed read phase."""
from pathlib import Path
import subprocess as sp
import tempfile
import time
import sys

adapter = Path(sys.argv[1]).resolve()
def git(root,*args):
    return sp.check_output(['git','--no-optional-locks','-c','user.name=t',
        '-c','user.email=t@example.invalid',*args],cwd=root,text=True,timeout=5)

with tempfile.TemporaryDirectory() as t:
    cases=[]
    for i in range(20):
        root=Path(t)/str(i)
        root.mkdir()
        git(root,'init','-q')
        for attempt in range(4):
            if time.time()%1 > .85:
                time.sleep(.16)
            file=root/'a.txt'
            file.write_text('first\n'+str(attempt))
            git(root,'add','.')
            git(root,'commit','-qm','fixture')
            idx=root/'.git/index'
            stamp=idx.stat().st_mtime_ns
            file.write_text('other\n'+str(attempt))
            if stamp//10**9 == file.stat().st_mtime_ns//10**9:
                break
        else:
            raise RuntimeError('could not establish same-second edit')
        cases.append((root,stamp))
    time.sleep(1.1)
    for root,stamp in cases:
        assert ' M a.txt' in git(root,'status','--porcelain')
        out=sp.check_output([adapter,'invoke','--id','git_workspace','--state',Path(t)/'state',
             '--workspace',root,'--op','status'],text=True,timeout=10)
        assert 'status=ok' in out and 'CLEAN no' in out and 'UNSTAGED code=M path=a.txt' in out,out
        assert (root/'.git/index').stat().st_mtime_ns==stamp
    print('PASS real Git and reader saw all 20 edits, index timestamps unchanged')
