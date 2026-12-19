# shared palette definitions (SMS 2-bit RGB)
BG = [(0,0,0),(3,3,3),(0,0,1),(1,0,2),(2,1,3),(1,0,1),(0,1,1),(0,0,1),
      (1,1,1),(1,1,2),(3,2,0),(2,0,0),(0,3,3),(0,1,3),(3,3,0),(3,0,2)]
def sms_byte(c): return c[0] | (c[1] << 2) | (c[2] << 4)
def rgb8(c): return tuple(v*85 for v in c)
