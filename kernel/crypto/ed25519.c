#include "ed25519.h"
#include "sha512.h"
#include <stddef.h>
#include <stdint.h>

/* Ed25519 arithmetic based on the compact radix-2^16 Edwards formulas. */
typedef int64_t ed_gf[16];
typedef ed_gf ed_point[4];

static const ed_gf ed_gf0 = {0};
static const ed_gf ed_gf1 = {1};
static const ed_gf ed_D = {0x78a3,0x1359,0x4dca,0x75eb,0xd8ab,0x4141,0x0a4d,0x0070,0xe898,0x7779,0x4079,0x8cc7,0xfe73,0x2b6f,0x6cee,0x5203};
static const ed_gf ed_D2 = {0xf159,0x26b2,0x9b94,0xebd6,0xb156,0x8283,0x149a,0x00e0,0xd130,0xeef3,0x80f2,0x198e,0xfce7,0x56df,0xd9dc,0x2406};
static const ed_gf ed_X = {0xd51a,0x8f25,0x2d60,0xc956,0xa7b2,0x9525,0xc760,0x692c,0xdc5c,0xfdd6,0xe231,0xc0a4,0x53fe,0xcd6e,0x36d3,0x2169};
static const ed_gf ed_Y = {0x6658,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666};
static const ed_gf ed_I = {0xa0b0,0x4a0e,0x1b27,0xc4ee,0xe478,0xad2f,0x1806,0x2f43,0xd7a7,0x3dfb,0x0099,0x2b4d,0xdf0b,0x4fc1,0x2480,0x2b83};
static const uint8_t ed_L[32] = {0xed,0xd3,0xf5,0x5c,0x1a,0x63,0x12,0x58,0xd6,0x9c,0xf7,0xa2,0xde,0xf9,0xde,0x14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x10};

static void ed_wipe(void *p, size_t n) { volatile uint8_t *v=(volatile uint8_t *)p; while(n--) *v++=0; }
static void ed_set(ed_gf r,const ed_gf a){for(int i=0;i<16;i++)r[i]=a[i];}
static void ed_car(ed_gf o){for(int i=0;i<16;i++){int64_t c;o[i]+=(int64_t)1<<16;c=o[i]>>16;o[(i+1)*(i<15)]+=c-1+37*(c-1)*(i==15);o[i]-=c*((int64_t)1<<16);}}
static void ed_sel(ed_gf p,ed_gf q,int b){int64_t c=~(int64_t)(b-1);for(int i=0;i<16;i++){int64_t t=c&(p[i]^q[i]);p[i]^=t;q[i]^=t;}}
static void ed_pack25519(uint8_t o[32],const ed_gf n){int b;ed_gf m,t;ed_set(t,n);ed_car(t);ed_car(t);ed_car(t);for(int j=0;j<2;j++){m[0]=t[0]-0xffed;for(int i=1;i<15;i++){m[i]=t[i]-0xffff-((m[i-1]>>16)&1);m[i-1]&=0xffff;}m[15]=t[15]-0x7fff-((m[14]>>16)&1);b=(int)((m[15]>>16)&1);m[14]&=0xffff;ed_sel(t,m,1-b);}for(int i=0;i<16;i++){o[2*i]=(uint8_t)t[i];o[2*i+1]=(uint8_t)(t[i]>>8);}ed_wipe(m,sizeof(m));ed_wipe(t,sizeof(t));}
static void ed_unpack25519(ed_gf o,const uint8_t n[32]){for(int i=0;i<16;i++)o[i]=(int64_t)n[2*i]+((int64_t)n[2*i+1]<<8);o[15]&=0x7fff;}
static void ed_A(ed_gf o,const ed_gf a,const ed_gf b){for(int i=0;i<16;i++)o[i]=a[i]+b[i];}
static void ed_Z(ed_gf o,const ed_gf a,const ed_gf b){for(int i=0;i<16;i++)o[i]=a[i]-b[i];}
static void ed_M(ed_gf o,const ed_gf a,const ed_gf b){int64_t t[31]={0};for(int i=0;i<16;i++)for(int j=0;j<16;j++)t[i+j]+=a[i]*b[j];for(int i=0;i<15;i++)t[i]+=38*t[i+16];for(int i=0;i<16;i++)o[i]=t[i];ed_car(o);ed_car(o);ed_wipe(t,sizeof(t));}
static void ed_S(ed_gf o,const ed_gf a){ed_M(o,a,a);}
static void ed_inv(ed_gf o,const ed_gf in){ed_gf c;ed_set(c,in);for(int a=253;a>=0;a--){ed_S(c,c);if(a!=2&&a!=4)ed_M(c,c,in);}ed_set(o,c);ed_wipe(c,sizeof(c));}
static void ed_pow2523(ed_gf o,const ed_gf in){ed_gf c;ed_set(c,in);for(int a=250;a>=0;a--){ed_S(c,c);if(a!=1)ed_M(c,c,in);}ed_set(o,c);ed_wipe(c,sizeof(c));}
static int ed_neq(const ed_gf a,const ed_gf b){uint8_t x[32],y[32],d=0;ed_pack25519(x,a);ed_pack25519(y,b);for(int i=0;i<32;i++)d|=x[i]^y[i];ed_wipe(x,32);ed_wipe(y,32);return d!=0;}
static int ed_par(const ed_gf a){uint8_t x[32];ed_pack25519(x,a);int r=x[0]&1;ed_wipe(x,32);return r;}
static void ed_add(ed_point p,const ed_point q){ed_gf a,b,c,d,e,f,g,h,t;ed_Z(a,p[1],p[0]);ed_Z(t,q[1],q[0]);ed_M(a,a,t);ed_A(b,p[0],p[1]);ed_A(t,q[0],q[1]);ed_M(b,b,t);ed_M(c,p[3],q[3]);ed_M(c,c,ed_D2);ed_M(d,p[2],q[2]);ed_A(d,d,d);ed_Z(e,b,a);ed_Z(f,d,c);ed_A(g,d,c);ed_A(h,b,a);ed_M(p[0],e,f);ed_M(p[1],h,g);ed_M(p[2],g,f);ed_M(p[3],e,h);ed_wipe(a,sizeof(a));ed_wipe(b,sizeof(b));ed_wipe(c,sizeof(c));ed_wipe(d,sizeof(d));ed_wipe(e,sizeof(e));ed_wipe(f,sizeof(f));ed_wipe(g,sizeof(g));ed_wipe(h,sizeof(h));ed_wipe(t,sizeof(t));}
static void ed_cswap(ed_point p,ed_point q,uint8_t b){for(int i=0;i<4;i++)ed_sel(p[i],q[i],b);}
static void ed_scalarmult(ed_point p,ed_point q,const uint8_t s[32]){ed_set(p[0],ed_gf0);ed_set(p[1],ed_gf1);ed_set(p[2],ed_gf1);ed_set(p[3],ed_gf0);for(int i=255;i>=0;i--){uint8_t b=(s[i>>3]>>(i&7))&1;ed_cswap(p,q,b);ed_add(q,p);ed_add(p,p);ed_cswap(p,q,b);}}
static void ed_scalarbase(ed_point p,const uint8_t s[32]){ed_point q;ed_set(q[0],ed_X);ed_set(q[1],ed_Y);ed_set(q[2],ed_gf1);ed_M(q[3],ed_X,ed_Y);ed_scalarmult(p,q,s);ed_wipe(q,sizeof(q));}
static void ed_packpoint(uint8_t r[32],const ed_point p){ed_gf tx,ty,zi;ed_inv(zi,p[2]);ed_M(tx,p[0],zi);ed_M(ty,p[1],zi);ed_pack25519(r,ty);r[31]^=(uint8_t)(ed_par(tx)<<7);ed_wipe(tx,sizeof(tx));ed_wipe(ty,sizeof(ty));ed_wipe(zi,sizeof(zi));}
static int ed_unpackneg(ed_point r,const uint8_t p[32]){ed_gf t,chk,num,den,den2,den4,den6;uint8_t canonical[32];ed_unpack25519(r[1],p);ed_pack25519(canonical,r[1]);canonical[31]|=p[31]&0x80;uint8_t diff=0;for(int i=0;i<32;i++)diff|=canonical[i]^p[i];if(diff){ed_wipe(canonical,32);return -1;}ed_wipe(canonical,32);ed_set(r[2],ed_gf1);ed_S(num,r[1]);ed_M(den,num,ed_D);ed_Z(num,num,r[2]);ed_A(den,r[2],den);ed_S(den2,den);ed_S(den4,den2);ed_M(den6,den4,den2);ed_M(t,den6,num);ed_M(t,t,den);ed_pow2523(t,t);ed_M(t,t,num);ed_M(t,t,den);ed_M(t,t,den);ed_M(r[0],t,den);ed_S(chk,r[0]);ed_M(chk,chk,den);if(ed_neq(chk,num))ed_M(r[0],r[0],ed_I);ed_S(chk,r[0]);ed_M(chk,chk,den);if(ed_neq(chk,num)){ed_wipe(t,sizeof(t));ed_wipe(chk,sizeof(chk));ed_wipe(num,sizeof(num));ed_wipe(den,sizeof(den));ed_wipe(den2,sizeof(den2));ed_wipe(den4,sizeof(den4));ed_wipe(den6,sizeof(den6));return -1;}if(ed_par(r[0])==(p[31]>>7))ed_Z(r[0],ed_gf0,r[0]);ed_M(r[3],r[0],r[1]);ed_wipe(t,sizeof(t));ed_wipe(chk,sizeof(chk));ed_wipe(num,sizeof(num));ed_wipe(den,sizeof(den));ed_wipe(den2,sizeof(den2));ed_wipe(den4,sizeof(den4));ed_wipe(den6,sizeof(den6));return 0;}
static void ed_modL(uint8_t r[32],int64_t x[64]){int64_t carry;for(int i=63;i>=32;i--){carry=0;for(int j=i-32;j<i-12;j++){x[j]+=carry-16*x[i]*ed_L[j-(i-32)];carry=(x[j]+128)>>8;x[j]-=carry*256;}x[i-12]+=carry;x[i]=0;}carry=0;for(int j=0;j<32;j++){x[j]+=carry-(x[31]>>4)*ed_L[j];carry=x[j]>>8;x[j]&=255;}for(int j=0;j<32;j++)x[j]-=carry*ed_L[j];for(int i=0;i<32;i++){if(i<31)x[i+1]+=x[i]>>8;r[i]=(uint8_t)(x[i]&255);}}
static void ed_reduce(uint8_t r[64]){int64_t x[64];for(int i=0;i<64;i++)x[i]=r[i];ed_modL(r,x);ed_wipe(x,sizeof(x));}
static int ed_scalar_canonical(const uint8_t s[32]){for(int i=31;i>=0;i--){if(s[i]<ed_L[i])return 1;if(s[i]>ed_L[i])return 0;}return 0;}
static int ed_bytes_equal(const uint8_t *a,const uint8_t *b,size_t n){uint8_t d=0;for(size_t i=0;i<n;i++)d|=a[i]^b[i];return d==0;}
static void ed_hash2(uint8_t out[64],const uint8_t *a,size_t al,const uint8_t *b,size_t bl){sha512_context_t c;sha512_init(&c);sha512_update(&c,a,al);sha512_update(&c,b,bl);sha512_final(&c,out);}
static void ed_hash3(uint8_t out[64],const uint8_t *a,size_t al,const uint8_t *b,size_t bl,const uint8_t *c,size_t cl){sha512_context_t h;sha512_init(&h);sha512_update(&h,a,al);sha512_update(&h,b,bl);sha512_update(&h,c,cl);sha512_final(&h,out);}

int ed25519_public_key(uint8_t public_key[32],const uint8_t seed[32]){if(!public_key||!seed)return 0;uint8_t d[64];ed_point p;sha512_compute(seed,32,d);d[0]&=248;d[31]&=127;d[31]|=64;ed_scalarbase(p,d);ed_packpoint(public_key,p);ed_wipe(d,sizeof(d));ed_wipe(p,sizeof(p));return 1;}
int ed25519_sign(uint8_t signature[64],const uint8_t *message,size_t message_length,const uint8_t seed[32]){if(!signature||!seed||(!message&&message_length)){if(signature)ed_wipe(signature,64);return 0;}uint8_t d[64],r[64],h[64],pk[32];int64_t x[64]={0};ed_point p;sha512_compute(seed,32,d);d[0]&=248;d[31]&=127;d[31]|=64;ed_scalarbase(p,d);ed_packpoint(pk,p);ed_hash2(r,d+32,32,message,message_length);ed_reduce(r);ed_scalarbase(p,r);ed_packpoint(signature,p);ed_hash3(h,signature,32,pk,32,message,message_length);ed_reduce(h);for(int i=0;i<32;i++)x[i]=r[i];for(int i=0;i<32;i++)for(int j=0;j<32;j++)x[i+j]+=(int64_t)h[i]*d[j];ed_modL(signature+32,x);ed_wipe(d,sizeof(d));ed_wipe(r,sizeof(r));ed_wipe(h,sizeof(h));ed_wipe(pk,sizeof(pk));ed_wipe(x,sizeof(x));ed_wipe(p,sizeof(p));return 1;}
int ed25519_verify(const uint8_t signature[64],const uint8_t *message,size_t message_length,const uint8_t public_key[32]){if(!signature||!public_key||(!message&&message_length))return 0;if(!ed_scalar_canonical(signature+32))return 0;ed_point q,p,small,qcheck;uint8_t h[64],check[32],eight[32]={8},identity[32]={1};if(ed_unpackneg(q,public_key)!=0)return 0;/* Reject small-order public keys without modifying the decoded key. */for(int k=0;k<4;k++)ed_set(qcheck[k],q[k]);ed_scalarmult(small,qcheck,eight);ed_packpoint(check,small);uint8_t diff=0;for(int i=0;i<32;i++)diff|=check[i]^identity[i];ed_wipe(small,sizeof(small));ed_wipe(qcheck,sizeof(qcheck));ed_wipe(check,sizeof(check));if(diff==0){ed_wipe(q,sizeof(q));return 0;}if(ed_unpackneg(small,signature)!=0){ed_wipe(q,sizeof(q));return 0;}ed_wipe(small,sizeof(small));ed_hash3(h,signature,32,public_key,32,message,message_length);ed_reduce(h);ed_scalarmult(p,q,h);ed_scalarbase(q,signature+32);ed_add(p,q);ed_packpoint(check,p);diff=0;for(int i=0;i<32;i++)diff|=check[i]^signature[i];ed_wipe(h,sizeof(h));ed_wipe(check,sizeof(check));ed_wipe(p,sizeof(p));ed_wipe(q,sizeof(q));return diff==0;}

int ed25519_self_test(void){static const uint8_t seed[32]={0x9d,0x61,0xb1,0x9d,0xef,0xfd,0x5a,0x60,0xba,0x84,0x4a,0xf4,0x92,0xec,0x2c,0xc4,0x44,0x49,0xc5,0x69,0x7b,0x32,0x69,0x19,0x70,0x3b,0xac,0x03,0x1c,0xae,0x7f,0x60};static const uint8_t expected_pk[32]={0xd7,0x5a,0x98,0x01,0x82,0xb1,0x0a,0xb7,0xd5,0x4b,0xfe,0xd3,0xc9,0x64,0x07,0x3a,0x0e,0xe1,0x72,0xf3,0xda,0xa6,0x23,0x25,0xaf,0x02,0x1a,0x68,0xf7,0x07,0x51,0x1a};static const uint8_t expected_sig[64]={0xe5,0x56,0x43,0x00,0xc3,0x60,0xac,0x72,0x90,0x86,0xe2,0xcc,0x80,0x6e,0x82,0x8a,0x84,0x87,0x7f,0x1e,0xb8,0xe5,0xd9,0x74,0xd8,0x73,0xe0,0x65,0x22,0x49,0x01,0x55,0x5f,0xb8,0x82,0x15,0x90,0xa3,0x3b,0xac,0xc6,0x1e,0x39,0x70,0x1c,0xf9,0xb4,0x6b,0xd2,0x5b,0xf5,0xf0,0x59,0x5b,0xbe,0x24,0x65,0x51,0x41,0x43,0x8e,0x7a,0x10,0x0b};uint8_t pk[32],sig[64],bad[64];int ok1=ed25519_public_key(pk,seed)&&ed_bytes_equal(pk,expected_pk,32);int ok2=ed25519_sign(sig,NULL,0,seed)&&ed_bytes_equal(sig,expected_sig,64);int ok3=ed25519_verify(sig,NULL,0,pk);sig[0]^=1;int ok4=!ed25519_verify(sig,NULL,0,pk);sig[0]^=1;for(int i=0;i<64;i++)bad[i]=sig[i];for(int i=32;i<64;i++)bad[i]=0xff;int ok5=!ed25519_verify(bad,NULL,0,pk);
    static const uint8_t seed2[32]={0x4c,0xcd,0x08,0x9b,0x28,0xff,0x96,0xda,0x9d,0xb6,0xc3,0x46,0xec,0x11,0x4e,0x0f,0x5b,0x8a,0x31,0x9f,0x35,0xab,0xa6,0x24,0xda,0x8c,0xf6,0xed,0x4f,0xb8,0xa6,0xfb};
    static const uint8_t pk2_expected[32]={0x3d,0x40,0x17,0xc3,0xe8,0x43,0x89,0x5a,0x92,0xb7,0x0a,0xa7,0x4d,0x1b,0x7e,0xbc,0x9c,0x98,0x2c,0xcf,0x2e,0xc4,0x96,0x8c,0xc0,0xcd,0x55,0xf1,0x2a,0xf4,0x66,0x0c};
    static const uint8_t sig2_expected[64]={0x92,0xa0,0x09,0xa9,0xf0,0xd4,0xca,0xb8,0x72,0x0e,0x82,0x0b,0x5f,0x64,0x25,0x40,0xa2,0xb2,0x7b,0x54,0x16,0x50,0x3f,0x8f,0xb3,0x76,0x22,0x23,0xeb,0xdb,0x69,0xda,0x08,0x5a,0xc1,0xe4,0x3e,0x15,0x99,0x6e,0x45,0x8f,0x36,0x13,0xd0,0xf1,0x1d,0x8c,0x38,0x7b,0x2e,0xae,0xb4,0x30,0x2a,0xee,0xb0,0x0d,0x29,0x16,0x12,0xbb,0x0c,0x00};
    uint8_t pk2[32],sig2[64],message=0x72;
    int ok6=ed25519_public_key(pk2,seed2)&&ed_bytes_equal(pk2,pk2_expected,32);
    int ok7=ed25519_sign(sig2,&message,1,seed2)&&ed_bytes_equal(sig2,sig2_expected,64);
    int ok8=ed25519_verify(sig2,&message,1,pk2);
    int ok9=!ed25519_verify(sig2,&message,0,pk2);
    uint8_t zero_key[32]={0};
    int ok10=!ed25519_verify(sig2,&message,1,zero_key);
    ed_wipe(pk,sizeof(pk));ed_wipe(sig,sizeof(sig));ed_wipe(bad,sizeof(bad));
    ed_wipe(pk2,sizeof(pk2));ed_wipe(sig2,sizeof(sig2));
    return(ok1&&ok2&&ok3&&ok4&&ok5&&ok6&&ok7&&ok8&&ok9&&ok10)?0:-1;}
