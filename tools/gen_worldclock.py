#!/usr/bin/env python3
"""Generate offline regional time zones from the build host's IANA tzdata."""
import datetime as dt
import json
import re
from pathlib import Path
from zoneinfo import ZoneInfo

root = Path('/usr/share/zoneinfo')
start = int(dt.datetime(2020, 1, 1, tzinfo=dt.timezone.utc).timestamp())
end = int(dt.datetime(2051, 1, 1, tzinfo=dt.timezone.utc).timestamp())
def coord(s, n):
    return (-1 if s[0]=='-' else 1)*(int(s[1:n+1])+int(s[n+1:n+3])/60+(int(s[n+3:])/3600 if len(s)>n+3 else 0))
def state(z, t):
    d=dt.datetime.fromtimestamp(t, dt.timezone.utc).astimezone(z)
    return int(d.utcoffset().total_seconds()//60), bool(d.dst()), d.tzname()
rows=[]
for line in (root/'zone.tab').read_text().splitlines():
    if not line or line.startswith('#'): continue
    country, coords, name, *_ = line.split('\t')
    split=next(i for i in range(1,len(coords)) if coords[i] in '+-')
    rows.append((name, country, coord(coords[:split],2), coord(coords[split:],3)))
rows.sort()
q=json.dumps
out=['/* Generated from IANA zone.tab; UTC transitions 2020–2050. */']
entries=[]; transitions=[]; spans=[]; known={}
for i,(name,country,lat,lon) in enumerate(rows):
    z=ZoneInfo(name)
    old=state(z,start)
    first=len(transitions)
    transitions.append((start,*old))
    t=start
    while t<end:
        nxt=min(t+86400,end)
        new=state(z,nxt)
        if new!=old:
            lo,hi=t,nxt
            while hi-lo>1:
                mid=(lo+hi)//2
                if state(z,mid)==old: lo=mid
                else: hi=mid
            transitions.append((hi,*new))
            old=new
        t=nxt
    mine=tuple(transitions[first:])
    if mine in known: del transitions[first:] # zones with the same clock changes share one list
    spans.append(known.setdefault(mine,(first,len(mine))))
    off,_,abbr=state(z,start)
    label=name.split('/')[-1].replace('_',' ')
    entries.append('{'+','.join([q(name),q(label),q(name),str(off),'NULL',str(lat),str(lon),q(country),q(abbr),'NULL'])+'},')
# Keep the map picker sorted across both the hand-curated cities and the
# generated IANA catalogue. Appending two individually sorted groups breaks
# longitude order and wheel navigation at their boundary.
source = (Path(__file__).resolve().parents[1] / 'src/worldclock.c').read_text()
base = source.split('const struct wc_city WC_CITIES[] = {', 1)[1].split('#define WC_GENERATE_CITIES', 1)[0]
base_lons = []
pattern = re.compile(r'^\s*\{"[^"]+",\s*"[^"]+",\s*"[^"]+",\s*-?\d+,\s*[^,]+,\s*-?\d+(?:\.\d+)?,\s*(-?\d+(?:\.\d+)?),')
for line in base.splitlines():
    if line.lstrip().startswith('{"'):
        match = pattern.match(line)
        if not match:
            raise ValueError('Cannot parse built-in city longitude: ' + line)
        base_lons.append(float(match.group(1)))
if len(base_lons) != 49:
    raise ValueError(f'Expected 49 built-in cities, got {len(base_lons)}')
all_lons = base_lons + [lon for _, _, _, lon in rows]
map_order = sorted(range(len(all_lons)), key=lambda i: (all_lons[i], i))
out+=['#ifdef WC_GENERATE_CITIES',*entries,'#elif defined(WC_GENERATE_ORDER)',','.join(map(str,map_order))+',','#else','static const struct wc_transition wc_transitions[] = {']
out += ['{%d,%d,%d,%s},'%(t,o,d,q(a)) for t,o,d,a in transitions]
out+=['};','static const struct wc_span wc_spans[] = {']+['{%d,%d},'%s for s in spans]+['};','#endif']
Path('src/worldclock_data.inc').write_text('\n'.join(out)+'\n')
