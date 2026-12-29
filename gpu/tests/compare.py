"""compare.py REFERENCE RESULT: verdicts and node counts of two runs, groups in any order."""
import collections
import sys


def read(path):
    groups = collections.defaultdict(list)
    with open(path) as f:
        for line in f:
            number, code, nodes, _ = line.split('\t')
            groups[number].append((code if code in '0129' else '3', nodes))
    return groups


a, b = read(sys.argv[1]), read(sys.argv[2])
count = collections.Counter()
conflicts, others = [], []
for number in sorted(a.keys() | b.keys()):
    x, y = a.get(number, []), b.get(number, [])
    if len(x) != len(y):
        others.append(number)
    for p, q in zip(x, y):
        count[p[0] + q[0]] += 1
        if {p[0], q[0]} == {'1', '2'}:
            conflicts.append(number)
        elif p != q:
            others.append(number)
names = {'0': 'skipped', '1': 'mate', '2': 'no mate', '3': 'open', '9': 'refused'}
for k, n in count.most_common():
    print(f'{names[k[0]]:>8} / {names[k[1]]:<8} {n}')
print('mate against no mate:', len(conflicts), conflicts[:5])
print('other differences in verdict or nodes:', len(others), others[:5])
sys.exit(bool(conflicts or others))
