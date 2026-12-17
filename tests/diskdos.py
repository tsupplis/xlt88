"""Explicit DISK7 application port for single-user DOS 1.0.

Keep the historical source unchanged. Emit a separately reviewable MAC file.
No application names or source patterns are recognized by the translator.
"""
from pathlib import Path
import sys


def port_source(text):
    def edit(start, end, replacement):
        nonlocal text
        if text.count(start) != 1 or text.count(end) != 1:
            raise ValueError(f'Review DISK7 port at {start!r}')
        a = text.index(start)
        b = text.index(end,a+len(start))
        text = text[:a] + replacement + text[b:]

    # DOS has no CP/M allocation vector. Show logical sizes rounded to KiB
    # and use the free-record service where available. Reject user switches
    # in the existing command parser before opening a destination.
    edit('\tMVI\tC,GETPARM','; s t o r a g e',''' MVI A,7
 STA B$MASK
 LXI D,SPACEBUF
 MVI C,26
 CALL BDOS
 LDA FCB
 DCR A
 MOV E,A
 MVI C,FRESPC
 CALL BDOS
 PUSH PSW
 LXI D,TBUF
 MVI C,26
 CALL BDOS
 POP PSW
 ORA A
 JNZ NOSPACE
 MVI C,3
 CALL SCALE
 LDA SPACEBUF+2
 ORA A
 JNZ BIGDISK
 LHLD SPACEBUF
 CALL DECOUT
 CALL ILPRT
 DB ' KiB free on DOS drive ',0
 JMP FREEND
BIGDISK MVI C,10
 CALL SCALE
 LHLD SPACEBUF
 CALL DECOUT
 CALL ILPRT
 DB ' MiB free on DOS drive ',0
 JMP FREEND
SCALE LXI H,SPACEBUF+2
 MVI B,3
 ORA A
SHIFTREC MOV A,M
 RAR
 MOV M,A
 DCX H
 DJNZ SHIFTREC
 DCR C
 JRNZ SCALE
 RET
SPACEBUF DS 3
NOSPACE CALL ILPRT
 DB 'Free space unavailable on DOS drive ',0
FREEND LDA DRNAME
 CALL TYPE
 JMP CRLF
DRNAME DB 0

''')
    edit('SETEXIT\tLDA\tMAXDR','\n\tINR\tA\n\tMOV\tB,A\n\tLDA\tCMDBUF+2','''SETEXIT LDA R$U$A
 ORA A
 JNZ ERRET
 LDA MAXDR''')

    # Reserve both objects in the load image. There is no CP/M memory
    # ceiling at PSP:0006. A one-file directory must initialize CRC too.
    edit('RING\tSET\tLAST','; assembly origin','')
    edit('TO$RING\tDCR\tA','\n\tADD\tA\t\t;times 32','''TO$RING PUSH PSW
 LHLD RINGPOS
 LXI D,RING+3328
 CALL CMPDEHL
 JNZ ROOM
 CALL ILPRT
 DB 'Directory exceeds 256 entries',CR,LF,0
 JMP CPM$CCP
ROOM POP PSW
 DCR A''')
    edit('\tSHLD\tBUFSTART','\tLXI\tD,RING+13\t;compare',''' PUSH H
 LXI H,DOSBUF
 SHLD BUFSTART
 POP H
''')
    edit('\tJZ\tCMDLOOP\t\t;go to command loop','; sort ring',' JZ DOSINIT\n\n')
    edit('\tCALL\tINITCRC','; buffer size suitable','''DOSINIT CALL INITCRC
 LXI H,32
 SHLD REC$MAX

''')
    edit('; cp/m system functions','RDCON\tEQU','''RING DS 3328
DOSBUF DS 4096

''')
    return text


if __name__ == '__main__':
    source = Path(__file__).resolve().parents[1]/'examples'/'disk7.mac'
    sys.stdout.write(port_source(source.read_text()))
