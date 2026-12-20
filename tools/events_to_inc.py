"""Turns FairProfileEvents.txt (event, offset, weight, a, b, ticker, flags, flags) into src/events.inc, the table
built into the plugin: {event, weight, a, b, ticker}. python events_to_inc.py FairProfileEvents.txt src/events.inc"""
import sys
rows = []
for line in open(sys.argv[1], encoding='utf-8'):
    p = line.rstrip('\n').split('\t')
    if len(p) < 6 or not p[0].startswith('0x'): continue
    rows.append('    {%s, %sf, %d, %d, %s},' % (p[0], repr(float(p[2])), int(p[3]), int(p[4]), p[5]))
with open(sys.argv[2], 'w', encoding='utf-8', newline='\n') as f:
    f.write('// Made by tools/events_to_inc.py from FairProfileEvents.txt: the events of GTA VI 1.0.2.1\'s story\n')
    f.write('// temperamenttuning.zmt (pack/story000/story000.rpf/levels/americas/script_data.rpf). %d events.\n' % len(rows))
    f.write('\n'.join(rows) + '\n')
print(len(rows), 'events ->', sys.argv[2])
