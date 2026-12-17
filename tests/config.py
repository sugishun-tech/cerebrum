#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify integer options, CLI, protocol mode, network roundtrip and rejection."""
import json, subprocess, sys, tempfile, tomllib
from pathlib import Path

engine = str(Path(sys.argv[1] if len(sys.argv)>1 else "./cerebrum").resolve())
def run(*args, input="", expect=0):
    p=subprocess.run([engine,*args],input=input,text=True,capture_output=True,timeout=60)
    if p.returncode!=expect or "runtime error:" in p.stderr:
        raise RuntimeError((args,p.returncode,p.stdout[-400:],p.stderr[-400:]))
    return p.stdout

def main():
    defs=json.loads(run("--list-params"))
    base=tomllib.loads(run("--dump-config"))
    assert base=={p["name"]:p["default"] for p in defs}
    assert base==tomllib.loads(Path("config.toml").read_text())
    for p in defs:
        k=p["name"]
        for v in [p["min"],p["max"]]:
            assert tomllib.loads(run("--set",f"{k}={v}","--dump-config"))[k]==v
        run("--set",f"{k}={p['max']+1}",expect=2)
    print("OK",len(defs),"parameters incl. both boundaries and rejection")
    uci=run("--extended","uci")
    assert all("option name Cerebrum."+k+" type spin" in uci for k in base)
    assert "Cerebrum." not in run("uci")
    changes="".join(f"setoption name Cerebrum.{k} value {v}\n" for k,v in base.items())
    out=run("--extended",input=changes+"isready\nquit\n")
    assert "readyok" in out and "Unknown option" not in out
    with tempfile.TemporaryDirectory() as tmp:
        config=Path(tmp)/"test parameters.toml"
        config.write_text("# Config\nLMRScale = 96 # percent\n")
        assert tomllib.loads(run("--config",str(config),"--dump-config"))['LMRScale']==96
        config.write_text("Unsupported = 1\n")
        run("--validate-config",str(config),expect=2)
        print("OK extended UCI and config parser")
        from hashlib import sha256
        expected=Path("network.sha256").read_text().split()[0]
        first=Path(tmp)/"net 1.nnue"
        second=Path(tmp)/"net 2.nnue"
        log=Path(tmp)/"debug.log"
        out=run(input=f"""setoption name Debug Log File value {log}
position startpos moves d2d4 d7d5 c2c4 e7e6 b1c3 g8f6
eval
export_net {first}
setoption name EvalFile value {first}
isready
eval
export_net {second}
setoption name EvalFile value {config}
isready
eval
quit
""")
        for f in [first,second]:
            assert sha256(f.read_bytes()).hexdigest()==expected
        assert "cannot load" in out and "readyok" in log.read_text()
        # Embedded rows may be mapped read-only while custom networks
        # have their own storage. Verify both paths and fallback.
        scores = [line for line in out.splitlines() if "Final evaluation" in line]
        assert len(scores) == 3 and len(set(scores)) == 1, scores
        print("OK export, external reload, fallback, spaces in paths and debug log")
    print("PASS")
if __name__=="__main__":
    main()
