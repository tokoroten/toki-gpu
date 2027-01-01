# The field "reply". replies.py PROGRAM
import json, subprocess, sys
def ask(lines, *args):
    out = subprocess.run([sys.argv[1], 'hash=1', *args], input='\n'.join(x if isinstance(x, str) else json.dumps(x) for x in lines) + '\n', capture_output=True, text=True, encoding='utf8')
    return out.returncode, [x for x in out.stdout.splitlines() if x]
fail = []
take = '4k4/4G4/9/9/9/9/9/9/9 w - 1'
near = '9/9/9/9/9/9/4k4/9/4L4 w r 1'     # a lance from afar: king moves, a rook dropped between
other, later = '8k/8R/9/9/9/9/9/9/9 w R 1', 's8/1k7/9/9/1R7/9/9/9/9 w R 1'   # only another reply escapes; none does
cases = [(take, '5a5b', 'k', ''), (near, 'R*5h', 'k', ''), (other, '1a2a', 'n', '1a1b'), (later, '8b7a', 'l', '')]
code, got = ask([{'id': i, 'sfen': s, 'reply': r, 'asked': True} for i, (s, r, *_) in enumerate(cases)], 'nodes=30000')
got = {x['id']: x for x in map(json.loads, got)}
for i, (s, r, a, n) in enumerate(cases):
    if (got[i].get('answer'), got[i].get('next', '')) != (a, n): fail.append(f'{s} {r}: {got[i]}')
# The same answers and nodes one by one, all together, in another order and as plain lines.
lines = [{'id': i, 'sfen': s, 'reply': r} for i, (s, r, *_) in enumerate(cases * 40)]
one = {x['id']: x for l in lines[:len(cases)] for x in map(json.loads, ask([l], 'nodes=30000')[1])}
for x in map(json.loads, ask(lines[::-1], 'nodes=30000')[1]):
    y = one[x['id'] % len(cases)]
    if {k: v for k, v in x.items() if k != 'id'} != {k: v for k, v in y.items() if k != 'id'}: fail.append('order'); break
_, plain = ask(['7\t%s\t5a5b' % take], 'nodes=30000')
if plain[0].split('\t')[:4] != ['7', 'k', '', str(one[0]['limit'])]: fail.append('plain line')
bad = {'illegal': {'sfen': take, 'reply': '5a5c'}, 'spelling': {'sfen': take, 'reply': '5a'}, 'check stays': {'sfen': near, 'reply': '5g5h'}, 'turn': {'sfen': '4k4/9/4P4/9/9/9/9/9/9 b G 1', 'reply': 'G*5b'},
       'ufz': {'sfen': take, 'reply': '5a5b', 'ufz': 'allow'}, 'length': {'sfen': take, 'reply': '5a5b', 'rulef': 'tsume', 'post': 'MinLength'}, 'group': {'sfen': take, 'reply': '5a5b', 'group': 1}, 'asked': {'sfen': take, 'reply': '5a5b', 'asked': 1}}
for x in map(json.loads, ask([{'id': k, **v} for k, v in bad.items()])[1]):
    if x.get('verdict') != 'error': fail.append('accepted: ' + x['id'])
# A line too long or with a zero byte gets one answer and does not disturb the next one.
g = '{"id":%d,"sfen":"' + take + '","reply":"5a5b"}'
for first in ((g % 1).ljust(8191), (g % 1).ljust(70000), chr(0) + g % 1):
    _, o = ask([first, g % 2], 'nodes=30000')
    if len(o) != 2 or json.loads(o[1]) != {'id': 2, 'answer': 'k', 'limit': 1000, 'nodes': 1}: fail.append('line of %d' % len(first))
# A caller that gives nothing more before it has every answer: none may stay behind.
import threading
p = subprocess.Popen([sys.argv[1], 'hash=1', 'nodes=30000'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
watch = threading.Timer(120, p.kill); watch.start()
for turn in range(5):
    p.stdin.write('\n'.join(map(json.dumps, lines)) + '\n'); p.stdin.flush()
    if len([1 for _ in lines if p.stdout.readline()]) != len(lines): fail.append('an answer was held back'); break
watch.cancel(); p.stdin.close(); p.wait()
for a, want in (('steps=1000,30000', 0), ('steps=5,3', 2), ('steps=0', 2), ('steps=1,2,3,4,5,6,7,8,9', 2), ('asked=true', 0), ('asked=1', 2), ('version', 0)):
    if ask([], a)[0] != want: fail.append('argument ' + a)
print('failed: ' + '; '.join(fail) if fail else 'replies as documented')
sys.exit(bool(fail))
