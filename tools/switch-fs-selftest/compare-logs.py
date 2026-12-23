"""Compare completed FS selftests by case, API, operation and normalized Result."""
import re
import sys
from pathlib import Path


def load(path):
    rows = Path(path).read_text(encoding='utf-8').splitlines()
    if not rows or not rows[0].startswith('Switch FS Selftest ') or not rows[-1].startswith('summary completed=1 '):
        raise ValueError(f'Incomplete report: {path}')
    print(Path(path).name, rows[0].split(' root=')[0], rows[-1])
    cases, detail = {}, {}
    for row in rows:
        header = re.match(r'case=(\S+) api=(standard|native) ', row)
        if not header:
            continue
        key = header.groups()
        fields = dict(re.findall(r'(\w+)=([^ ]*)', row))
        if fields.get('op') == 'list' and fields.get('status') == 'FAIL':
            detail[key] = 'count=' + fields['count'] + ' reported=' + fields.get('reported', 'NA')
        if 'outcome' not in fields:
            continue
        if key in cases:
            raise ValueError(f'Duplicate result: {key}')
        result = fields.get('first', fields['outcome'])
        if key[1] == 'native' and ':0x' in result:
            op, code = result.split(':')
            rc = int(code, 16)
            result = f'{op}:module={rc & 511}/desc={(rc >> 9) & 8191}'
        cases[key] = (result, fields.get('failed_path_bytes'), detail.get(key))
    if len(cases) != 88 or any((case, api) not in cases for case, _ in cases for api in ('standard', 'native')):
        raise ValueError('Expected 44 paired cases')
    return cases


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit('Usage: python -I compare-logs.py baseline.log other.log [more.log ...]')
    baseline = load(sys.argv[1])
    for filename in sys.argv[2:]:
        other = load(filename)
        if baseline.keys() != other.keys():
            raise ValueError('Case sets differ')
        changes = [k for k in baseline if baseline[k] != other[k]]
        for key in changes:
            print(*key, baseline[key], '->', other[key])
        print('Changed outcomes:', len(changes), 'of', len(baseline))
