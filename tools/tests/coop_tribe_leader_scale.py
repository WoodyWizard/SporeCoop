"""A native leader change on the guest must also move the leader's size."""

import re
import time

from coop_tribe_chief_removed import chiefs
from coop_tribe_epic import scales
from coop_tribe_leader_sync import members
from harness import waiter
from twoinst import Checks, start

wait = waiter(step=0.5, final=True)


def sizes(con):
    return [(int(i), float(size), float(base)) for i, size, base in
            re.findall(r' (\d+):([\d.]+)/([\d.]+)', scales(con)[1])]


def main():
    host, guest = start('tribe')
    ck = Checks()
    time.sleep(8)
    marks = {int(i) for i in chiefs(host).values()}
    people = members(host)
    leader = next((i for i in marks if i in people and people[i][2]), None)
    plain = next((i for i, _, _ in sizes(guest) if i in people and i not in marks), None)
    if not ck(leader and plain, f'player leader #{leader} and ordinary adult #{plain}'):
        return ck.result()
    reply = guest.call(f'coop.tribe chief {plain}')['out']
    ck('leader=1' in reply, 'the guest temporarily elected the other member')
    ck(wait(lambda: members(guest).get(leader, (0, 0, False))[2], 15), 'the original leader is back')
    time.sleep(3)
    live = {i: (actual, base) for i, actual, base in sizes(guest)}
    print('  active:', live)
    if not ck(leader in live and plain in live, 'both adults are still present'):
        return ck.result()
    current, base = live[leader]
    ck(abs(current - base * 1.3) < 0.03, 'the restored leader has the co-op bonus on its leader size')
    ck(live[plain][0] < base - 0.01, 'the former leader is an ordinary adult again')
    guest.call('coop.leave')
    time.sleep(3)
    solo = sizes(guest)
    print('  solo:', solo)
    # Only the native leader has a stable desired size. Ordinary adults sample a range.
    ck(len(solo) == len(live) and sum(abs(actual - base) < 0.01 for _, actual, _ in solo) == 1
       and all(abs(actual - base) < 0.01 for _, actual, desired in solo if abs(desired - base) < 0.01),
       'after leave only the native leader has leader size')
    ck.faults(host=host, guest=guest)
    return ck.result()


if __name__ == '__main__':
    raise SystemExit(main())
