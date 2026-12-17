"""Measure PCE monitor clock budgets for matched, unmodified CP/M-86 builds."""
from pathlib import Path
import os
import subprocess
import tempfile
import pce8088
from xltseq import translated_pair

cpu = os.environ.get('XLT_CPU_EMU') or 'pce-ibmpc'
cases = {
    'count': (' lxi b,1000\nagain: dcx b\n mov a,b\n ora c\n jnz again\n', 0),
    'copies': (' mvi a,0\n mvi l,200\nagain: mov d,l\n mov b,d\n mov c,b\n mov d,c\n add d\n add b\n add c\n dcr l\n jnz again\n', 3*20100%256),
    'arith': (' lxi h,0\n lxi d,123\n mvi b,200\nagain: dad d\n dcr b\n jnz again\n mov a,h\n xra l\n', (24600>>8)^(24600%256)),
}

def budget(work,code):
    (work/'test.bin').write_bytes(code)
    def finished(ticks):
        commands = ['load pce.bin bin 0000:0000','load test.bin bin 1000:0100',
                    'r cs 0','r ip 410','pq c',f'c {ticks:x}','save tick.out bin 0000:0500 b','q']
        output = work/'tick.out'
        output.unlink(missing_ok=True)
        result = subprocess.run([cpu,'-c','pc.cfg','-p','8088','-s','0','-t','null'],
                                cwd=work,input=('\n'.join(commands)+'\n').encode(),capture_output=True,timeout=5,check=True)
        assert b'model=8088' in result.stdout+result.stderr
        data = output.read_bytes()
        assert len(data)==11 and data[0] in (0,1)
        if data[0]:
            assert data[1:4] == b'\x01\0Y',data
        return data[0]
    # The completion byte stays set in the stop loop. Restart from
    # identical RAM and CPU state for each binary-search trial.
    low,high=0,0x40000
    assert finished(high)
    while high-low>16:
        mid=(low+high)//2
        if finished(mid):
            high=mid
        else:
            low=mid
    assert not finished(low) and finished(high)
    return high

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    pce8088.prepare(work)
    print('PCE 8088 clock budget rounded up to 16 ticks (XLT86, xlt88)')
    for name,(body,answer) in cases.items():
        source = ' org 100h\n'+body+f""" cpi {answer}
 mvi e,78
 jnz show
 mvi e,89
show: mvi c,2
 call 5
 jmp 0
 end
"""
        assert translated_pair(work,source)==(b'Y',b'Y'),name
        images = [pce8088.image(work,n,'cpm86') for n in ('probe','new')]
        assert pce8088.run(work,cpu,images) == [b'Y',b'Y']
        print(name,*(budget(work,code) for code in images),flush=True)
