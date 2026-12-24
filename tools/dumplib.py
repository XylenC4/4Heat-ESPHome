from machine import Pin
import sys, time
# SWD host wiring to the module's P2 header, picked by board.
if 'C6' in sys.implementation._machine:      # ESP32-C6 SuperMini
    RST, CLK, DIO = 20, 19, 18
    SIG = [18, 19, 20]
else:                                         # ESP32-S3 (original setup)
    RST, CLK, DIO = 13, 9, 8
    SIG = [5, 8, 9, 11, 12, 13]

def pulse_reset(ms=50):
    """Pulse the module's nRESET low for `ms` milliseconds."""
    p = Pin(RST, Pin.OUT, value=1); p.value(0); time.sleep_ms(ms); p.value(1)

class SWD:
    def __init__(s,ck,io):
        s.ck=Pin(ck,Pin.OUT,value=1,drive=Pin.DRIVE_0); s.ion=io
        s.io=Pin(io,Pin.OUT,value=1,drive=Pin.DRIVE_0)
    def rel(s):
        Pin(s.ion,Pin.IN,Pin.PULL_UP); s.ck=s.ck
    def w(s,v,n):
        ck=s.ck; io=s.io
        for i in range(n):
            io.value((v>>i)&1); ck.value(0); ck.value(1)
    def r(s,n):
        ck=s.ck; io=s.iin; v=0
        for i in range(n):
            ck.value(0); v|=io.value()<<i; ck.value(1)
        return v
    def drive(s): s.io=Pin(s.ion,Pin.OUT,value=1,drive=Pin.DRIVE_0)
    def turn(s):
        s.ck.value(0); s.ck.value(1)
    def reset(s):
        s.drive(); s.w(0xFFFFFFFF,32); s.w(0xFFFFFFFF,24)
    def xfer(s,ap,rnw,a,data=0):
        req=1|(ap<<1)|(rnw<<2)|((a>>2)&3)<<3
        par=(ap+rnw+((a>>2)&1)+((a>>3)&1))&1
        req|=par<<5|1<<7
        s.drive(); s.w(req,8)
        s.iin=Pin(s.ion,Pin.IN,Pin.PULL_UP); s.turn()
        ack=s.r(3)
        if ack!=1:
            s.turn(); s.drive(); s.w(0,8); return ack,None
        if rnw:
            d=s.r(32); p=s.r(1); s.turn(); s.drive(); s.w(0,8); return ack,d
        s.turn(); s.drive(); s.w(data,32)
        s.w(bin(data).count('1')&1,1); s.w(0,8); return ack,0
    def connect(s):
        s.reset(); s.w(0xE79E,16); s.reset(); s.w(0,8)
        return s.xfer(0,1,0)
def init(s):
    a,d=s.connect(); assert a==1,(a,d)
    s.xfer(0,0,0,0x1E); s.xfer(0,0,4,0x50000000)
    for _ in range(20):
        a,d=s.xfer(0,1,4)
        if d and (d>>28)==0xF: break
    s.xfer(0,0,8,0); s.xfer(1,0,0,0x23000012)   # word, autoinc single
def rd(s,addr):
    s.xfer(1,0,4,addr); s.xfer(1,1,0xC); a,d=s.xfer(0,1,0xC); return d
def dump(s,addr,n,fn):
    import hashlib
    h=hashlib.sha256(); f=open(fn,'wb'); buf=bytearray(4); t=time.ticks_ms()
    end=addr+n
    while addr<end:
        blk=min(1024-(addr&1023),end-addr)
        s.xfer(1,0,4,addr); s.xfer(1,1,0xC)
        out=bytearray(blk)
        for i in range(0,blk,4):
            if i+4<blk: a,d=s.xfer(1,1,0xC)
            else: a,d=s.xfer(0,1,0xC)
            if a!=1: raise Exception('ack %d at %x'%(a,addr+i))
            out[i]=d&255; out[i+1]=(d>>8)&255; out[i+2]=(d>>16)&255; out[i+3]=d>>24
        f.write(out); h.update(out); addr+=blk
        if (addr&0x3FFF)==0: print('%06x %ds'%(addr,time.ticks_diff(time.ticks_ms(),t)//1000))
    f.close(); return h.digest()
