"""Check replay order and run the RTC script against a regular file only."""
import asyncio
from pathlib import Path
import subprocess
import tempfile
import textwrap
from types import SimpleNamespace

board = Path(__file__).resolve().parents[1]
monitor = (board.parents[2] / 'package/epntool/epntool_monitor.py').read_text()
body = monitor[monitor.index('                # Set both history'):monitor.index('                environment = ')]
events = []
UART_TX, LOG = 'app', 'bmc'
args = SimpleNamespace(timeout=2)


async def control(client, command, timeout):
    events.append(command)


class Client:
    async def start_notify(self, channel, callback):
        callback(channel, b'prefix')
        events.append(channel)


def receiver(name):
    def consume(channel, data):
        assert channel == name and data == b'prefix'
        assert events[:2] == ['uart-replay', 'log-replay']
    return consume


exec('async def test(client):\n' + textwrap.indent(textwrap.dedent(body), '    '))
asyncio.run(test(Client()))
assert events == ['uart-replay', 'log-replay', 'app', 'bmc']
print('Monitor order', events)

with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    nvmem = tmp / 'rtc/nvmem'
    (tmp / 'rtc/device/rtc@7090000').mkdir(parents=True)
    (tmp / 'rtc/device/of_node').symlink_to('rtc@7090000')
    script = (board / 'overlay/usr/sbin/mstm-fel').read_text().replace('/sys/bus/nvmem/devices/', './')
    script = script.replace('\t\tsync\n', '').replace('\t\treboot\n',
        '\t\tdd if="$nvmem" bs=4 skip=7 count=1 of=readback 2>/dev/null\n\t\t(exit "$1")\n')
    assert '\t\treboot\n' not in script and '/sys/' not in script
    script = script.replace('sleep 30', ':')
    (tmp / 'rtc.sh').write_text(script)
    for rc in (0, 1):
        nvmem.write_bytes(b'!'*64)
        result = subprocess.run(['busybox', 'sh', 'rtc.sh', str(rc)], cwd=tmp, timeout=3)
        assert result.returncode == 1 and (tmp / 'readback').read_bytes() == b'MTSM'
        assert nvmem.read_bytes() == b'!' * 28 + bytes(4) + b'!' * 32
        (tmp / 'readback').unlink()
        print('RTC aligned write and cancellation passed', rc)
