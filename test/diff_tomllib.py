#!/usr/bin/env python3
# Differential test of the table rules against Python's tomllib (3.11+):
# random documents built from a few keys, so that keys collide, tables are
# redefined and dotted keys meet headers, with padding that takes tables
# past the key index's list limit. Both must accept the same documents and
# give the same values.
#
#   test/diff_tomllib.py build/pomodoro_json [seed] [count]
import json, random, subprocess, sys, tomllib

KEYS = ['a', 'b', 'c', 'd']

def key(rng):
    n = rng.choice([1, 1, 1, 2, 2, 3])
    return '.'.join(rng.choice(KEYS) for _ in range(n))

def value(rng, depth=0):
    r = rng.random()
    if depth < 2 and r < 0.15:
        items = [f'{key(rng)} = {value(rng, depth + 1)}' for _ in range(rng.randint(0, 3))]
        if rng.random() < 0.2:
            items += [f'p{i} = {i}' for i in range(rng.randint(5, 12))]
        rng.shuffle(items)
        return '{' + ', '.join(items) + '}'
    if depth < 2 and r < 0.25:
        return '[' + ', '.join(value(rng, depth + 1) for _ in range(rng.randint(0, 3))) + ']'
    return str(rng.randint(0, 9))

def document(rng):
    lines = []
    for _ in range(rng.randint(1, 14)):
        r = rng.random()
        if r < 0.2:
            lines.append(f'[{key(rng)}]')
        elif r < 0.35:
            lines.append(f'[[{key(rng)}]]')
        elif r < 0.4:
            lines += [f'q{i} = {i}' for i in range(rng.randint(5, 12))]
        else:
            lines.append(f'{key(rng)} = {value(rng)}')
    return '\n'.join(lines) + '\n'

def tagged(v):
    if isinstance(v, dict):
        return {k: tagged(x) for k, x in v.items()}
    if isinstance(v, list):
        return [tagged(x) for x in v]
    return {'type': 'integer', 'value': str(v)}

def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 5000
    valid = invalid = mismatches = 0
    for i in range(n):
        doc = document(rng)
        try:
            want = tagged(tomllib.loads(doc))
        except tomllib.TOMLDecodeError:
            want = None
        p = subprocess.run([sys.argv[1]], input=doc.encode(), capture_output=True)
        got = json.loads(p.stdout) if p.returncode == 0 else None
        if p.returncode not in (0, 1) or got != want:
            mismatches += 1
            if mismatches <= 5:
                print('MISMATCH', 'tomllib', 'error' if want is None else 'ok',
                      'pomodoro', 'error' if got is None else 'ok')
                print(doc)
        if want is None: invalid += 1
        else: valid += 1
    print(f'{n} documents ({valid} valid, {invalid} invalid), {mismatches} mismatches')
    sys.exit(1 if mismatches else 0)

main()
