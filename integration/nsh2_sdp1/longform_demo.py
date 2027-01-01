"""Offline supervised resident witness. Deterministic untrained GGUF, actual CPU sampling."""
import os
from pathlib import Path
import struct
import tempfile
import sys
import time
from resident_smoke import Client, KEY, write, check, snapshot_rows


def run(root, length, requested, wall, ctx, outcome, stop, accepted=None, training=16384):
    alphabet = ''.join(chr(i) for i in range(33,127) if chr(i) not in '<>|')
    chain = [alphabet[i//len(alphabet)] + alphabet[i%len(alphabet)] for i in range(length)]
    model = root / 'chain.gguf'
    write(model, 'qwen2', context=training, chain=chain)
    store = root/'store'
    args = ('--context', str(ctx), '--tokens', str(requested), '--generation-ms', str(wall))
    with Client(store, model, profile="qwen4", extra=args) as c:
        c.ready()
        c.event_timeout = wall/1000+15
        n = 1
        if not requested:
            cancelled, _ = c.finish(1, c.start(1, "Stop this."), "cancelled", cancel=True)
            check(cancelled["pin"] == "new")
            n = 2
        start=time.monotonic()
        terminal,_=c.finish(n,c.start(n,'Explain arithmetic.'),outcome)
        prompt, sampled, actual=struct.unpack_from('<III',bytes.fromhex(terminal['final_hex']),4)
        c.send("diag",turn=n)
        info=c.next('diag')['accounting']
        call=info['operations'][-1]['calls'][-1]
        print('elapsed',round(time.monotonic()-start,3),'prompt',prompt,'sampled',sampled,'accepted',actual,
              'stop',terminal['stop'],'commit',terminal['committed'],'call',call,flush=True)
        b=call['budget']
        check(b['requested_output']==requested and b['requested_context']==ctx and b['generation_ms']==wall)
        check(b['automatic']==(requested==0) and b['context']==min(ctx,training))
        check(b['available']==b['context']-prompt-16 and b['effective']==min(requested or max(1536,b['context']//2),b['available']))
        check(call['output']==actual and terminal['stop']==stop and terminal['text']==''.join(chain[:actual]))
        if stop == 4:
            check(actual == b['effective'])
        if accepted is not None:
            check(actual==accepted)
        path=store/(KEY+'.sdp')
        if outcome=='completed':
            check(c.previews and sampled==actual+1 and len(snapshot_rows(path.read_bytes(),KEY,False))==1)
        else:
            check(terminal['pin']=='new' and not path.exists())
        c.quit()


def regression(root):
    for name, params in (
        ("explicit", (900, 850, 120000, 4096, "partial", 4, 850)),
        ("automatic", (900, 0, 120000, 4096, "completed", 1, 900)),
        ("fit", (900, 8192, 120000, 1024, "partial", 4)),
        ("reduced", (900, 8192, 120000, 12288, "completed", 1, 900, 2048)),
    ):
        sub = root / name
        sub.mkdir()
        run(sub, *params)
    # One authenticated channel per turn, then re-admit from the verified pin.
    store = root / "rotate"
    model = root / "short.gguf"
    write(model, "granite")
    with Client(store, model, extra=("--tokens", "0", "--generation-ms", "300000")) as c:
        c.ready()
        initial = c.session
        for n in range(1,17):
            last,_ = c.finish(n,c.start(n,"hello "+str(n)),"completed",last_channel=n==16)
        path = store / (KEY+".sdp")
        prior = snapshot_rows(path.read_bytes(), KEY, False)
        c.send("recover")
        ready = c.ready()
        check(c.session != initial and ready["pin"] == last["pin"])
        new,_ = c.finish(17,c.start(17,"continue"),"completed")
        rows = snapshot_rows(path.read_bytes(), KEY, False)
        check(len(rows)==4 and rows[:3]==prior[1:] and new["pin"]!=last["pin"])
        c.quit()
        print("PASS 16 turns one load, channel exhaustion, re-authenticated turn 17, exact pinned continuity")


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        os.environ['LOCALAPPDATA' if os.name=='nt' else 'HOME']=tmp
        if sys.argv[2:] == ["quick"]:
            regression(Path(tmp))
        elif sys.argv[2:] == ["deadline"]:
            run(Path(tmp),8191,8192,1000,12288,"partial",7)
        elif sys.argv[2:] == ["cap"]:
            run(Path(tmp),8192,8192,1800000,12288,"partial",4,8192)
        else:
            check(len(sys.argv)==2)
            run(Path(tmp),8191,8192,1800000,12288,"completed",1,8191)
