import os
import shutil
import signal
import resource
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

resource.setrlimit(resource.RLIMIT_CORE,(0,0))
for key,cap in [(resource.RLIMIT_AS,2<<30),(resource.RLIMIT_FSIZE,128<<20),(resource.RLIMIT_CPU,75)]:
    soft,hard = resource.getrlimit(key)
    if soft == resource.RLIM_INFINITY or soft > cap:
        resource.setrlimit(key,(cap,hard))

def say(*args):
    print('EVIDENCE',*args)

def edit(file,old,new):
    text=file.read_text()
    assert text.count(old)==1
    file.write_text(text.replace(old,new))

def command(path,*args):
    subprocess.run(args,check=True,timeout=60,cwd=path)

def setup(name,change=None):
    path=root/name
    path.mkdir()
    for sub in ('src','tests','lang','tools'):
        shutil.copytree(sub,path/sub)
    shutil.copy('Makefile',path)
    if change:
        command(path,'git','apply','--unidiff-zero','tests/'+change+'.diff')
    return path

def run(path,target,expected=0):
    start=time.perf_counter()
    with tempfile.TemporaryFile() as out:
        with subprocess.Popen(['build/host/'+target],cwd=path,stdout=out,stderr=out) as p:
            signal.signal(signal.SIGALRM,lambda *_:p.kill())
            signal.alarm(40)
            _,code,usage=os.wait4(p.pid,0)
            p.returncode=os.waitstatus_to_exitcode(code)
            signal.alarm(0)
            ms=round((time.perf_counter()-start)*1000,2)
            out.seek(0)
            log=out.read().decode(errors='replace')
            for line in log.splitlines():
                if 'EVIDENCE' in line or 'Assertion' in line: say(path.name,line)
            if p.returncode!=expected:
                say('unexpected',path.name,p.returncode,log[-400:])
            return ms,usage.ru_maxrss,p.returncode

with tempfile.TemporaryDirectory() as temp:
    root=Path(temp)
    base,icons=setup('base'),setup('icons','icons')
    for path in (base,icons):
        command(path,'make','-s','build/host/test_tool_screens')
        command(path,'cc','-O2','-Wall','-Wextra','-Werror','-std=gnu11','-Isrc','-o','draw',
                'tests/draw_evidence.c','src/app.c','src/calendar_view.c','src/look.c','src/worldclock.c',
                'src/extra_tools.c','src/currency.c','src/q2_lang.c','-lm')
        command(path,'size','draw')
    draws=[[],[]]
    times=[[],[]]
    rss=[[],[]]
    for i in range(6):
        for j in (i%2,1-i%2):
            path=(base,icons)[j]
            draws[j].append(float(subprocess.check_output(['./draw'],cwd=path,timeout=20)))
            if i<4:
                ms,kb,rc=run(path,'test_tool_screens')
                assert rc==0
                times[j].append(ms)
                rss[j].append(kb)
    for kind,data in [('cpu_us_full_draw',draws),('screen_test_ms',times),('peak_KiB',rss)]:
        say(kind,data,'median',list(map(statistics.median,data)))

    for path in (base,setup('motion','motion')):
        file=path/'tests/test_main_loop.c'
        edit(file,'still = shown->still;',r'''still = shown->still;
    static int tally;
    if (!at) tally = faded;
    if (at == 1) printf("EVIDENCE reduced=%d blends=%d\n", still, faded-tally);''')
        command(path,'make','-s','build/host/test_main_loop')
        say(path.name,'main loop ms KiB result',run(path,'test_main_loop'))

    edit(base/'tests/test_tool_screens.c','    check_shapes();',r'''    check_shapes();
    open_tool(RANDOMIZER);
    app_open_tool(&app,RANDOMIZER);
    tap_at(290,50);
    app.extra.random.heads_count=app.extra.random.tails_count=9999999;
    tap_at(187,265);
    for(int frame=0;frame<=5;frame++,now+=64){
        draw();
        const char *heads=strstr(spoken,"Heads 999"), *tails=strstr(spoken,"Tails 999");
        assert(heads && tails && app.extra.random.heads_count==9999999 && app.extra.random.tails_count==9999999);
        printf("EVIDENCE coin frame=%d logical=9999999,9999999 display=%.13s %.13s\n",frame,heads,tails);
    }''')
    command(base,'make','-s','build/host/test_tool_screens')
    say('coin result',run(base,'test_tool_screens'))

    edit(icons/'src/app.c','18 + room / 2 < 14 + 16 + 8','room < -10000')
    command(icons,'make','-s','build/host/test_tool_screens')
    say('wide guard removed',run(icons,'test_tool_screens',-signal.SIGABRT))
