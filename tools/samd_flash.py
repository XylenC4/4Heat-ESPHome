# SAMD21 flash programming + memory access over SWD via NVMCTRL (AHB-AP).
# Pure module: import and call. Core must be halted while programming.
import time
from machine import Pin
from dumplib import SWD, init, RST, CLK, DIO

CSW=0x00; TAR=0x04; DRW=0x0C
DHCSR=0xE000EDF0
NVM=0x41004000
NVM_CTRLA=NVM+0x00; NVM_CTRLB=NVM+0x04; NVM_INTFLAG=NVM+0x14
NVM_STATUS=NVM+0x18; NVM_ADDR=NVM+0x1C

def apw(s,reg,val):
    for _ in range(12):
        ack,_=s.xfer(1,0,reg,val)
        if ack==1: return
    raise Exception('apw ack fail reg=%x'%reg)

def mem_wr(s,addr,val):
    apw(s,TAR,addr); apw(s,DRW,val)

def mem_rd(s,addr):
    apw(s,TAR,addr)
    s.xfer(1,1,DRW)
    for _ in range(12):
        ack,d=s.xfer(0,1,0x0C)
        if ack==1 and d is not None: return d
    return None

def attach(halt=True):
    """Deassert /RESET, init SWD, set CSW. Optionally halt the core."""
    Pin(RST,Pin.OUT,value=1); time.sleep_ms(50)
    s=SWD(CLK,DIO); init(s); apw(s,CSW,0x23000012)
    if halt:
        d=None
        for _ in range(400):
            mem_wr(s,DHCSR,0xA05F0003)
            d=mem_rd(s,DHCSR)
            if d and (d>>17)&1: break
    return s

def nvm_setup(s):
    cb=mem_rd(s,NVM_CTRLB)
    mem_wr(s,NVM_CTRLB,(cb or 0)|(1<<7))     # MANW=1

def _wait_ready(s):
    for _ in range(200000):
        f=mem_rd(s,NVM_INTFLAG)
        if f is not None and (f&1): return True
    return False
def _cmd(s,c):
    mem_wr(s,NVM_CTRLA,0xA500|c); return _wait_ready(s)
def erase_row(s,addr):
    mem_wr(s,NVM_ADDR,addr>>1); return _cmd(s,0x02)
def write_page(s,addr,words):
    _cmd(s,0x44)
    apw(s,TAR,addr)
    for w in words: apw(s,DRW,w)
    mem_wr(s,NVM_ADDR,addr>>1); return _cmd(s,0x04)

def _words(b):
    b=b+bytes((-len(b))%4)
    return [int.from_bytes(b[i:i+4],'little') for i in range(0,len(b),4)]

def program(s,dest,data):
    data=data+b'\xff'*((-len(data))%256)
    for r in range(0,len(data),256):
        erase_row(s,dest+r)
        for p in range(0,256,64):
            write_page(s,dest+r+p,_words(data[r+p:r+p+64]))

def verify(s,dest,data):
    for i in range(0,len(data),4):
        w=mem_rd(s,dest+i)
        exp=int.from_bytes((data[i:i+4]+b'\xff\xff\xff\xff')[:4],'little')
        if w!=exp: return False,dest+i,w,exp
    return True,0,0,0

# ---- core register access (for manual start) ----
DCRSR=0xE000EDF4; DCRDR=0xE000EDF8
def reg_wr(s,regno,val):
    mem_wr(s,DCRDR,val)
    mem_wr(s,DCRSR,regno|0x10000)
    for _ in range(200):
        d=mem_rd(s,DHCSR)
        if d and (d>>16)&1: return True
    return False

def manual_start(s,origin):
    """Start a flash image whose vector table is at `origin` (MSP, reset PC)."""
    msp=mem_rd(s,origin); pc=mem_rd(s,origin+4)
    reg_wr(s,13,msp); reg_wr(s,17,msp)   # SP, MSP
    reg_wr(s,15,pc)                      # PC (thumb bit already set in vector)
    reg_wr(s,16,0x01000000)              # xPSR Thumb
    mem_wr(s,DHCSR,0xA05F0001)           # resume (C_DEBUGEN, not halted)
    return msp,pc
