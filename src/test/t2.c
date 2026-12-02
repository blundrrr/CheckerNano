#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../checker/ck_crypto.h"
#include "../checker/ck_link.h"
#include "../checker/ck_tx.h"
static void hex(const char *l, const uint8_t *p, int n){ printf("%s ", l); for(int i=0;i<n;i++) printf("%02x",p[i]); printf("\n"); }
static int fails = 0;
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } }while(0)
static uint8_t ID_SYS[32];
static const uint8_t TOKEN[32]={0x06,0xdd,0xf6,0xe1,0xd7,0x65,0xa1,0x93,0xd9,0xcb,0xe1,0x46,0xce,0xeb,0x79,0xac,0x1c,0xb4,0x85,0xed,0x5f,0x5b,0x37,0x91,0x3a,0x8c,0xf5,0x85,0x7e,0xff,0x00,0xa9};
static size_t put_tx(uint8_t *m, const uint8_t *our, const uint8_t *to, const uint8_t *prog, const uint8_t *data, int nd, int nacc_ix2, int nsig){
  size_t p=0; m[p++]=nsig; m[p++]=0; m[p++]=1; m[p++]=3;
  memcpy(m+p,our,32); p+=32; memcpy(m+p,to,32); p+=32; memcpy(m+p,prog,32); p+=32;
  memset(m+p,7,32); p+=32;           /* blockhash */
  m[p++]=1; m[p++]=2; m[p++]=2; m[p++]=0; m[p++]=1; m[p++]=(uint8_t)nd; memcpy(m+p,data,nd); p+=nd; (void)nacc_ix2;
  return p;
}
static void got_frame(uint8_t t, const uint8_t *p, uint16_t n){ printf("frame %02x %u\n", t, n); (void)p; }
int main(void){
  /* --- signature, compared with Node by verify.js --- */
  uint8_t sk[32], pk[32], sig[64], msg[200];
  for(int i=0;i<32;i++) sk[i]=(uint8_t)(i*5+1);
  for(int i=0;i<200;i++) msg[i]=(uint8_t)(i*3+9);
  ck_ed25519_pubkey(sk,pk); ck_ed25519_sign(sk,pk,msg,200,sig);
  hex("SK",sk,32); hex("PK",pk,32); hex("MSG",msg,200); hex("SIG",sig,64);
  /* empty and 1232-byte messages must work too */
  uint8_t big[1232]; for(int i=0;i<1232;i++) big[i]=(uint8_t)i; ck_ed25519_sign(sk,pk,big,1232,sig); hex("SIGBIG",sig,64);
  /* --- number formatting --- */
  char b[40];
  ck_fmt_units(100000000ULL,9,9,2,b,sizeof b); CHECK(!strcmp(b,"0.10"));
  ck_fmt_units(1716023ULL,9,4,4,b,sizeof b);   CHECK(!strcmp(b,"0.0017"));
  ck_fmt_units(2418000000ULL,9,4,4,b,sizeof b);CHECK(!strcmp(b,"2.4180"));
  ck_fmt_sol3(900000ULL,b,sizeof b); CHECK(!strcmp(b,"0.001"));  ck_fmt_sol3(499999ULL,b,sizeof b); CHECK(!strcmp(b,"0.000"));
  ck_fmt_sol3(500000ULL,b,sizeof b); CHECK(!strcmp(b,"0.001"));  ck_fmt_sol3(2418000000ULL,b,sizeof b); CHECK(!strcmp(b,"2.418"));
  ck_fmt_sol3(1999500000ULL,b,sizeof b); CHECK(!strcmp(b,"2.000")); ck_fmt_sol3(18446744073709551615ULL,b,sizeof b); CHECK(b[0]);
  ck_fmt_units(1ULL,9,9,2,b,sizeof b);         CHECK(!strcmp(b,"0.000000001"));
  ck_fmt_units(18446744073709551615ULL,0,0,0,b,sizeof b); CHECK(!strcmp(b,"18446744073709551615"));
  ck_fmt_units(123456789012ULL,9,9,2,b,sizeof b); CHECK(!strcmp(b,"123.456789012"));
  ck_fmt_units(5000000ULL,6,6,2,b,sizeof b);   CHECK(!strcmp(b,"5.00"));
  /* --- transaction parser --- */
  uint8_t to[32]; memset(to,0xAB,32); uint8_t other[32]; memset(other,0x55,32);
  uint8_t d[12]={2,0,0,0, 0x00,0xe1,0xf5,0x05,0,0,0,0};   /* 100000000 lamports */
  uint8_t m[400]; size_t n; ck_tx_info_t t;
  n=put_tx(m,pk,to,ID_SYS,d,12,0,1);
  CHECK(ck_tx_parse(m,n,pk,&t)); CHECK(t.n_sol==1 && t.sol_lamports==100000000ULL && t.sol_to[0]==0xAB);
  CHECK(!ck_tx_parse(m,n,other,&t));  printf("wrong key: %s\n", t.err);              /* the fee payer is not our key */
  n=put_tx(m,pk,to,ID_SYS,d,12,0,2); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("2 sigs: %s\n",t.err);
  n=put_tx(m,pk,to,ID_SYS,d,12,0,1); CHECK(!ck_tx_parse(m,n-1,pk,&t)); printf("truncated: %s\n",t.err);
  uint8_t d2[12]={9,0,0,0}; n=put_tx(m,pk,to,ID_SYS,d2,12,0,1); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("system other: %s\n",t.err);
  n=put_tx(m,pk,to,other,d,12,0,1); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("unknown program: %s\n",t.err);
  uint8_t dt[10]={12,0x40,0x42,0x0f,0,0,0,0,0,6};          /* TransferChecked of 1_000_000 with 6 decimals; accounts [source, mint, destination, authority] */
  { size_t p=0; m[p++]=1;m[p++]=0;m[p++]=1;m[p++]=4; memcpy(m+p,pk,32);p+=32; memcpy(m+p,to,32);p+=32; memcpy(m+p,other,32);p+=32; memcpy(m+p,TOKEN,32);p+=32; memset(m+p,7,32);p+=32;
    m[p++]=1; m[p++]=3; m[p++]=4; m[p++]=0; m[p++]=2; m[p++]=1; m[p++]=0; m[p++]=10; memcpy(m+p,dt,10); p+=10; n=p; }
  /* accounts: 0 us (authority/source), 1 recipient, 2 mint, 3 token program; instruction: source=0 mint=2 destination=1 authority=0 */
  CHECK(ck_tx_parse(m,n,pk,&t)); CHECK(t.n_spl==1 && t.spl_amount==1000000 && t.spl_decimals==6 && t.spl_has_mint); printf("spl ok: amount=%llu to=%02x\n",(unsigned long long)t.spl_amount,t.spl_to[0]);
  /* SPL "Approve" (opcode 4) must be refused */
  m[n-10]=4; CHECK(!ck_tx_parse(m,n,pk,&t)); printf("approve: %s\n",t.err);
  /* --- fee limits: accounts [us, to, system, compute budget]; instructions: [limit], [price], transfer --- */
  {
    static const uint8_t CB[32]={0x03,0x06,0x46,0x6f,0xe5,0x21,0x17,0x32,0xff,0xec,0xad,0xba,0x72,0xc3,0x9b,0xe7,0xbc,0x8c,0xe5,0xbb,0xc5,0xf7,0x12,0x6b,0x2c,0x43,0x9b,0x3a,0x40,0x00,0x00,0x00};
    uint8_t lim[5]={2,0,0,0,0}, prc[9]={3,0,0,0,0,0,0,0,0}, tr[12]={2,0,0,0,0x00,0xe1,0xf5,0x05,0,0,0,0};
    #define BUILD_FEE(LIM_ON,PRC_ON) do{ size_t q=0; m[q++]=1;m[q++]=0;m[q++]=2;m[q++]=4; memcpy(m+q,pk,32);q+=32; memcpy(m+q,to,32);q+=32; memcpy(m+q,ID_SYS,32);q+=32; memcpy(m+q,CB,32);q+=32; memset(m+q,7,32);q+=32; \
      m[q++]=(uint8_t)(1+(LIM_ON)+(PRC_ON)); \
      if(LIM_ON){ m[q++]=3;m[q++]=0;m[q++]=5; memcpy(m+q,lim,5);q+=5; } \
      if(PRC_ON){ m[q++]=3;m[q++]=0;m[q++]=9; memcpy(m+q,prc,9);q+=9; } \
      m[q++]=2;m[q++]=2;m[q++]=0;m[q++]=1;m[q++]=12; memcpy(m+q,tr,12);q+=12; n=q; }while(0)
    /* no compute budget: base fee only */
    BUILD_FEE(0,0); CHECK(ck_tx_parse(m,n,pk,&t)); CHECK(t.prio_lamports==0 && t.fee_max_lamports==5000);
    /* 200000 units at 5000 micro-lamports = 1000 lamports of priority fee */
    lim[1]=0x40;lim[2]=0x0d;lim[3]=0x03;lim[4]=0;   /* 200000 */
    prc[1]=0x88;prc[2]=0x13;                         /* 5000 */
    BUILD_FEE(1,1); CHECK(ck_tx_parse(m,n,pk,&t)); CHECK(t.prio_lamports==1000 && t.fee_max_lamports==6000); printf("fee bound: %llu\n",(unsigned long long)t.fee_max_lamports);
    /* 1 micro-lamport per unit still rounds up to a whole lamport */
    memset(prc+1,0,8); prc[1]=1; BUILD_FEE(1,1); CHECK(ck_tx_parse(m,n,pk,&t)); CHECK(t.prio_lamports==1);
    /* a huge price is refused */
    memset(prc+1,0xFF,8); BUILD_FEE(1,1); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("huge price: %s\n",t.err);
    /* price within 2^43 but above the cap: 1.4M units at 4e6 micro-lamports = 5.6M lamports */
    memset(prc+1,0,8); prc[1]=0x00;prc[2]=0x09;prc[3]=0x3d;  /* 4,000,000 */
    lim[1]=0xC0;lim[2]=0x5C;lim[3]=0x15;lim[4]=0;             /* 1,400,000 */
    BUILD_FEE(1,1); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("above cap: %s\n",t.err);
    /* price without a limit assumes the protocol maximum */
    BUILD_FEE(0,1); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("price without limit: %s\n",t.err);
    /* limit above the protocol maximum */
    lim[1]=0xC1;lim[2]=0x5C;lim[3]=0x15; BUILD_FEE(1,0); CHECK(!ck_tx_parse(m,n,pk,&t)); printf("limit too high: %s\n",t.err);
    /* duplicate settings */
    lim[1]=0x40;lim[2]=0x0d;lim[3]=0x03; BUILD_FEE(1,0);
    { uint8_t dup[400]; size_t q=0; /* copy and double the limit instruction: header + 5 accounts, then 3 instructions */
      size_t hdr=4+5*32; memcpy(dup,m,hdr); q=hdr; dup[q++]=3; for(int k=0;k<2;k++){ dup[q++]=3;dup[q++]=0;dup[q++]=5; memcpy(dup+q,lim,5);q+=5; }
      dup[q++]=2;dup[q++]=2;dup[q++]=0;dup[q++]=1;dup[q++]=12; memcpy(dup+q,tr,12);q+=12;
      CHECK(!ck_tx_parse(dup,q,pk,&t)); printf("duplicate limit: %s\n",t.err); }
  }
  /* --- link framing --- */
  ck_link_t L; ck_link_init(&L,got_frame);
  uint8_t pay[33]; memcpy(pay,pk,32); pay[32]=CK_PROTO; uint8_t fr[64]; int fl=ck_link_encode(CK_T_HELLO,pay,33,fr,sizeof fr);
  hex("HELLOFRAME",fr,fl);
  uint8_t noisy[200]; int k=0; noisy[k++]=1;noisy[k++]=0xC4; memcpy(noisy+k,fr,fl); noisy[k+8]^=1; k+=fl; memcpy(noisy+k,fr,fl); k+=fl;
  ck_link_push(&L,noisy,k);                                  /* one corrupt and one good frame: exactly one "frame 01 33" */
  uint8_t c[9]={'1','2','3','4','5','6','7','8','9'}; CHECK(ck_crc16(c,9)==0x29B1);
  printf(fails?"TESTS FAILED\n":"C tests OK\n"); return fails;
}
