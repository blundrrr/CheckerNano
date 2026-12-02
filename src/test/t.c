#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../checker/ck_crypto.h"
static void hex(const char *l, const uint8_t *p, int n){ printf("%s ", l); for(int i=0;i<n;i++) printf("%02x",p[i]); printf("\n"); }
int main(int argc,char**argv){ (void)argc;
  uint8_t d[64], ent[16], k[64];
  for(int i=0;i<16;i++) ent[i]=(uint8_t)atoi(argv[1+i]);   /* entropy bytes from argv */
  ck_sha512("abc",3,d); hex("sha512",d,64);
  ck_sha256(ent,16,d); hex("sha256",d,32);
  uint16_t idx[12]; ck_entropy_to_words(ent,idx);
  char m[160]; ck_mnemonic_string(idx,m,sizeof m); printf("mnemonic %s\n",m);
  ck_kdf_t kd; ck_kdf_begin(&kd,m,strlen(m),"mnemonic",8,2048);
  int s=0; while(!ck_kdf_step(&kd,100)) s++;   /* resumable path */
  uint8_t seed[64]; ck_kdf_result(&kd,seed); hex("seed",seed,64);
  uint8_t sk[32],pk[32]; ck_solana_derive(seed,sk,pk); hex("sk",sk,32); hex("pk",pk,32);
  char a[45]; ck_b58_encode32(pk,a); printf("addr %s\n",a);
  /* wallet file round trip and AEAD */
  uint8_t rnd[28]; for(int i=0;i<28;i++) rnd[i]=i*7+3;
  uint8_t f[CK_WALLET_SIZE]; ck_wallet_header(f,rnd,pk);
  ck_kdf_begin(&kd,"123456",6,f+12,16,ck_wallet_iters(f)); while(!ck_kdf_step(&kd,5000));
  uint8_t key[64]; ck_kdf_result(&kd,key); hex("pinkey",key,32);
  ck_wallet_seal(f,key,ent); hex("file",f,CK_WALLET_SIZE);
  uint8_t out[16]; printf("open_ok %d\n", ck_wallet_open(f,key,out) && !memcmp(out,ent,16));
  ck_kdf_begin(&kd,"123457",6,f+12,16,ck_wallet_iters(f)); while(!ck_kdf_step(&kd,5000));
  ck_kdf_result(&kd,k); printf("wrongpin_rejected %d\n", !ck_wallet_open(f,k,out));
  f[50]^=1; printf("tamper_rejected %d\n", !ck_wallet_open(f,key,out));
  return 0;
}
