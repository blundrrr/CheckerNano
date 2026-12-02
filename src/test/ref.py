import sys,subprocess,hmac,hashlib,re
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives import serialization
W=re.findall(r'"([a-z]+)"',open('../checker/ck_words.h').read())
A="123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"
def b58(b):
    n=int.from_bytes(b,'big');s=''
    while n: n,r=divmod(n,58);s=A[r]+s
    return '1'*(len(b)-len(b.lstrip(b'\0')))+s
def words(ent):
    cs=hashlib.sha256(ent).digest()[0]>>4
    v=(int.from_bytes(ent,'big')<<4)|cs
    return [W[(v>>(11*(11-i)))&2047] for i in range(12)]
def pub(sk): return Ed25519PrivateKey.from_private_bytes(sk).public_key().public_bytes(serialization.Encoding.Raw,serialization.PublicFormat.Raw)
def slip(seed):
    I=hmac.new(b"ed25519 seed",seed,hashlib.sha512).digest()
    for i in (44,501,0,0):
        I=hmac.new(I[32:],b'\0'+I[:32]+((i|0x80000000).to_bytes(4,'big')),hashlib.sha512).digest()
    return I[:32]
def run(ent):
    out=subprocess.check_output(['./t']+[str(x) for x in ent]).decode().splitlines()
    r={l.split(' ',1)[0]:l.split(' ',1)[1] for l in out}
    m=' '.join(words(bytes(ent)))
    seed=hashlib.pbkdf2_hmac('sha512',m.encode(),b'mnemonic',2048)
    sk=slip(seed);pk=pub(sk)
    res=[True]
    def chk(n,exp):
        good=(r[n]==exp); res[0]&=good; print(f"{n:10s}",'OK' if good else f'FAIL\n  c={r[n]}\n  p={exp}')
    chk('sha512',hashlib.sha512(b'abc').hexdigest())
    chk('sha256',hashlib.sha256(bytes(ent)).hexdigest())
    chk('mnemonic',m); chk('seed',seed.hex()); chk('sk',sk.hex()); chk('pk',pk.hex()); chk('addr',b58(pk))
    f=bytes.fromhex(r['file']);rnd=bytes((i*7+3)%256 for i in range(28))
    key=hashlib.pbkdf2_hmac('sha512',b'123456',rnd[:16],50000)[:32]
    chk('pinkey',key.hex())
    pt=ChaCha20Poly1305(key).decrypt(f[28:40],f[72:104],f[:72])
    print('aead decrypt by cryptography lib:', 'OK' if pt==bytes(ent) else 'FAIL'); res[0]&=(pt==bytes(ent))
    for k in('open_ok','wrongpin_rejected','tamper_rejected'): chk(k,'1')
    return res[0],m,b58(pk)
import random
allok=True
# known vector: all-zero entropy = "abandon x11 about"
ok,m,a=run([0]*16); print(m,'\n',a); allok&=ok
for t in range(6):
    ok,m,a=run([random.randrange(256) for _ in range(16)]); allok&=ok
print("ALL OK" if allok else "SOME FAILED")
