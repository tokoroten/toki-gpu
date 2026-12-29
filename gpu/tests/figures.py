"""figures.py N SEED [--groups]: random figures (number, tab, SFEN) for the comparison with Toki.

Half have the attacker to move, half the defender in check. With --groups several
questions about figures with the same men share a number, and so a table.
Figures that the rules forbid are left in: both programs must refuse the same ones.
"""
import random
import sys

STOCK = {'P': 18, 'L': 4, 'N': 4, 'S': 4, 'G': 4, 'B': 2, 'R': 2}


def figure(rng, turn, men=None):
    if men is None:
        men = [rng.choice('PPPLLNNSSGGBR') for _ in range(rng.randint(3, 14))]
        men = [m for i, m in enumerate(men) if men[:i].count(m) < STOCK[m]]
    board = [[None] * 9 for _ in range(9)]
    kx, ky = rng.randrange(9), min(rng.randrange(9), rng.randrange(9))
    board[ky][kx] = 'k'
    hands = {'P': [0, 0], 'L': [0, 0], 'N': [0, 0], 'S': [0, 0], 'G': [0, 0], 'B': [0, 0], 'R': [0, 0]}
    for m in men:
        side = rng.random() < 0.35  # defender
        if rng.random() < 0.25:
            hands[m][side] += 1
            continue
        for _ in range(20):
            x, y = kx + rng.randint(-3, 3), ky + rng.randint(-3, 3)
            if 0 <= x < 9 and 0 <= y < 9 and board[y][x] is None:
                p = '+' if m != 'G' and rng.random() < 0.3 else ''
                board[y][x] = p + (m.lower() if side else m)
                break
        else:
            hands[m][side] += 1
    for m in STOCK:  # the rest belongs to the defender
        hands[m][1] += STOCK[m] - men.count(m)
    rows = []
    for row in board:
        s, empty = '', 0
        for c in row:
            if c is None:
                empty += 1
                continue
            s += (str(empty) if empty else '') + c
            empty = 0
        rows.append(s + (str(empty) if empty else ''))
    hand = ''
    for side in (0, 1):
        for m in 'RBGSNLP':
            n = hands[m][side]
            if n:
                hand += (str(n) if n > 1 else '') + (m.lower() if side else m)
    return '/'.join(rows) + ' ' + turn + ' ' + (hand or '-') + ' 1', men


def main():
    n, rng = int(sys.argv[1]), random.Random(int(sys.argv[2]))
    out = []
    i = 0
    while len(out) < n:
        i += 1
        turn = rng.choice('bw')
        text, men = figure(rng, turn)
        out.append(f'{i}\t{text}')
        if '--groups' in sys.argv:
            for _ in range(rng.randrange(12)):
                out.append(f'{i}\t{figure(rng, turn, men)[0]}')
    sys.stdout.write('\n'.join(out[:n]) + '\n')


main()
