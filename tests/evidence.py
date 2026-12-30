"""Temporary measurement on the upstream runner. No generated source leaves the scratch directory."""
import gzip
import json
import os
import resource
import shutil
import signal
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
for key, cap in [(resource.RLIMIT_AS, 2 << 30), (resource.RLIMIT_FSIZE, 128 << 20), (resource.RLIMIT_CPU, 100)]:
    soft, hard = resource.getrlimit(key)
    if soft == resource.RLIM_INFINITY or soft > cap:
        resource.setrlimit(key, (cap, hard))
main = 'test_main_loop'
card = 'test_card_failures'
probes = {
    'counter': (main, 'platform_q2.c', 'if (!panel.fade && extra_save(&app.extra)) continue;',
                'if (!panel.fade && extra_save(&app.extra) && app.extra.counter.save_error) continue;'),
    'clock': (card, 'app.c', 'memmove(at + 1, at, (size_t)(app->wc_count - row) * sizeof *at);',
              '/* skip restoration of following rows */'),
    'restart': (main, 'platform_q2.c', 'if (stopping && !opening_clip)',
               'if (stopping && !opening_clip && !app_rolling(&app, monotonic_ms()))'),
}
def say(*args):
    print("EVIDENCE", *args)

def compile_case(name, test, change='', mutant='', coverage=False):
    path = scratch / name
    path.mkdir()
    for sub in ('src','tests','lang','tools'):
        shutil.copytree(sub, path / sub)
    shutil.copy('Makefile', path)
    if change:
        subprocess.run(['git','apply','--unidiff-zero',str(Path('tests',change+'.diff').resolve())], cwd=path, check=True, timeout=8)
    if mutant:
        _, source, old, new = probes[mutant]
        file = path / 'src' / source
        text = file.read_text()
        assert text.count(old) == 1
        file.write_text(text.replace(old, new))
    binary = 'build/host/' + test
    flags = ['CFLAGS=-O2 -Wall -Wextra -Werror --coverage'] if coverage else []
    subprocess.run(['make','-s',binary]+flags, check=True, cwd=path, timeout=75)
    return path / binary

def run(binary):
    start = time.perf_counter()
    with tempfile.TemporaryFile() as out:
        with subprocess.Popen([binary], cwd=binary.parents[2], stdout=out, stderr=out) as p:
            def expiry(*_):
                p.kill()
            signal.signal(signal.SIGALRM, expiry)
            signal.alarm(35)
            _, status, usage = os.wait4(p.pid,0)
            p.returncode = os.waitstatus_to_exitcode(status)
            signal.alarm(0)
            ms = round((time.perf_counter()-start)*1000,2)
            out.seek(0)
            log = out.read().decode(errors='replace')
            if p.returncode:
                say(binary.parents[2].name, 'exit',p.returncode,log[-450:])
            return (p.returncode, ms, usage.ru_maxrss)

def coverage_of(binary):
    path = binary.parents[2]
    assert run(binary)[0] == 0
    subprocess.run(['gcov','-b','-j',*sorted(binary.parent.glob('*.gcno'))],cwd=path,
                   stdout=subprocess.DEVNULL,check=True,timeout=25)
    lines, branches = {}, {}
    for file in path.glob('*.gcov.json.gz'):
        with gzip.open(file) as f:
            for unit in json.load(f)['files']:
                filename = os.path.relpath(path / unit['file'], path)
                if not filename.startswith('src/'):
                    continue
                for row in unit['lines']:
                    loc = (filename,row['line_number'])
                    lines[loc] = lines.get(loc,False) or row['count']>0
                    for i,br in enumerate(row['branches']):
                        key = (file.name,loc,i)
                        branches[key] = branches.get(key,False) or br['count']>0
    assert lines and branches
    say(path.name, 'covered/total source lines and branch outcomes',sum(lines.values()),len(lines),sum(branches.values()),len(branches))
    return {k for k,v in lines.items() if v}

with tempfile.TemporaryDirectory() as temp:
    scratch=Path(temp)
    base, covered = {}, {}
    for key, (target,_,_,_) in probes.items():
        if target not in base:
            base[target] = compile_case(target,target)
        new = compile_case(key,target,key)
        times = [[],[]]
        rss = [[],[]]
        for trial in range(4):
            for i in (trial%2,1-trial%2):
                rc,ms,kb = run([base[target],new][i])
                assert rc == 0
                times[i].append(ms)
                rss[i].append(kb)
        say(key,'ms',times,'median',list(map(statistics.median,times)), 'peak KiB',rss)
        if target not in covered:
            covered[target] = coverage_of(compile_case(target+'-cov',target,coverage=True))
        additions = coverage_of(compile_case(key+'-cov',target,key,coverage=True))
        say(key,'source lines gained/lost',len(additions-covered[target]),len(covered[target]-additions))
    for key,(target,_,_,_) in probes.items():
        old = run(compile_case(key+'-old',target,mutant=key))
        new = run(compile_case(key+'-new',target,key,key))
        say(key,'mutation return codes',old[0],new[0])
    say('end')
