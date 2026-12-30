# Every option of toki-batch is obeyed or refused. options.py PROGRAM
import json, subprocess, sys
S = '4k4/9/4P4/9/9/9/9/9/9 b G 1'                 # gold mates
def ask(lines, *args):
    out = subprocess.run([sys.argv[1], *args], input='\n'.join(lines) + '\n', capture_output=True, text=True, encoding='utf8')
    return out.returncode, {str(x['id']): x for x in map(json.loads, filter(None, out.stdout.splitlines())) if 'id' in x}
good = {'none': {}, 'nodes': {'nodes': 50}, 'rulef': {'rulef': 'none'}, 'post': {'post': 'None'}, 'ufz': {'ufz': 'allow'}, 'ufz2': {'ufz': False}, 'yozume': {'yozume': False}, 'graph': {'graph': False}, 'other': {'hasYozume': False}, 'has': {'hasYozume': True, 'rulef': 'tsume', 'post': 'MinLength'}, 'length': {'rulef': 'tsume', 'post': 'MinLength'}}
bad = {'rulef': {'rulef': 'tsume'}, 'post': {'post': 'MinLength'}, 'both': {'rulef': 'tsume', 'post': 'MinLength', 'ufz': 'allow'}, 'ufz': {'ufz': 'maybe'}, 'yozume': {'yozume': True}, 'route': {'ufzRoute': True}, 'maxlen': {'maxlen': 5},
       'moves': {'moves': ['G*5b']}, 'zero': {'nodes': 0}, 'part': {'nodes': 1.5}, 'other': {'foo': 1}, 'sfen': {'sfen': ''},
       'has': {'hasYozume': True, 'ufz': 'allow'}, 'none': {'hasYozume': True, 'rulef': 'none'}, 'group': {'hasYozume': True, 'group': 'a'}}
lines = [json.dumps({'id': 'good ' + k, 'sfen': S, **v}) for k, v in good.items()] + [json.dumps({'id': 'bad ' + k, 'sfen': S, **v}) for k, v in bad.items()] + ['{"id":7', '{"id":8,"sfen":"%s","nodes":5,"nodes":6}' % S]
code, got = ask(lines, 'hash=1')
fail = [k for k in good if got.get('good ' + k, {}).get('verdict') != 'mate'] + [k for k in bad if got.get('bad ' + k, {}).get('verdict') != 'error']
if got['good has'].get('hasYozume') not in ('yes', 'no', 'open'): fail.append('hasYozume')
if got['good length'].get('mateLen') != 1 or 'hasYozume' in got['good length']: fail.append('mateLen')
if got.get('8', {}).get('verdict') != 'error': fail.append('field given twice')
for a in ('hash=0', 'hash=x', 'nodes=0', 'rounds=5,3', 'yozume=true', 'rulef=tsume', 'threads=2', 'foo'):
    if ask([], a)[0] != 2: fail.append('argument ' + a)
for a in ('threads=1', 'rulef=none', 'post=None', 'ufz=allow', 'hasYozume=true'):
    if ask([], a)[0] != 0: fail.append('argument ' + a)
print('failed: ' + ', '.join(fail) if fail else 'all options as documented')
sys.exit(bool(fail))
