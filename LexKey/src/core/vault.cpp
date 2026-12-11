#include "core/vault.h"
#include <windows.h>
#include <bcrypt.h>
#include <cstring>

namespace {
constexpr int SaltSize=32, NonceSize=12, TagSize=16, KeySize=32, Limit=4*1024*1024;
constexpr ULONGLONG Iterations=600000;
const QByteArray Magic("QSV1",4);
constexpr int HeaderSize=4+SaltSize+NonceSize;
struct Alg { BCRYPT_ALG_HANDLE h=nullptr; ~Alg(){if(h) BCryptCloseAlgorithmProvider(h,0);} };
struct Key { BCRYPT_KEY_HANDLE h=nullptr; ~Key(){if(h) BCryptDestroyKey(h);} };
struct Secret { QByteArray b; ~Secret(){Vault::wipe(b);} };
PUCHAR ptr(const QByteArray &b){return reinterpret_cast<PUCHAR>(const_cast<char*>(b.constData()));}
bool ok(NTSTATUS s){return s>=0;}
bool random(QByteArray &b){return ok(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(b.data()),ULONG(b.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG));}
bool transform(bool enc,const QByteArray &password,const QByteArray &header,const QByteArray &input,QByteArray &tag,QByteArray &out){
    Vault::wipe(out);
    if(password.isEmpty() || password.size()>4096 || input.isEmpty() || input.size()>Limit || header.size()!=HeaderSize || tag.size()!=TagSize) return false;
    Alg sha,aes; Secret material,object;
    material.b.resize(KeySize);
    if(!ok(BCryptOpenAlgorithmProvider(&sha.h,BCRYPT_SHA256_ALGORITHM,nullptr,BCRYPT_ALG_HANDLE_HMAC_FLAG))) return false;
    const QByteArray salt=header.mid(4,SaltSize);
    if(!ok(BCryptDeriveKeyPBKDF2(sha.h,ptr(password),ULONG(password.size()),ptr(salt),SaltSize,Iterations,reinterpret_cast<PUCHAR>(material.b.data()),KeySize,0))) return false;
    if(!ok(BCryptOpenAlgorithmProvider(&aes.h,BCRYPT_AES_ALGORITHM,nullptr,0))) return false;
    if(!ok(BCryptSetProperty(aes.h,BCRYPT_CHAINING_MODE,reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),sizeof(BCRYPT_CHAIN_MODE_GCM),0))) return false;
    DWORD size=0,ret=0;
    if(!ok(BCryptGetProperty(aes.h,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&ret,0)) || !size || size>1024*1024) return false;
    object.b.resize(int(size));
    Key key;
    if(!ok(BCryptGenerateSymmetricKey(aes.h,&key.h,reinterpret_cast<PUCHAR>(object.b.data()),size,reinterpret_cast<PUCHAR>(material.b.data()),KeySize,0))) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    const QByteArray nonce=header.mid(4+SaltSize,NonceSize);
    info.pbNonce=ptr(nonce); info.cbNonce=NonceSize;
    info.pbAuthData=ptr(header); info.cbAuthData=HeaderSize;
    info.pbTag=reinterpret_cast<PUCHAR>(tag.data()); info.cbTag=TagSize;
    out.resize(input.size());
    ULONG written=0;
    NTSTATUS status=enc ? BCryptEncrypt(key.h,ptr(input),ULONG(input.size()),&info,nullptr,0,reinterpret_cast<PUCHAR>(out.data()),ULONG(out.size()),&written,0)
                       : BCryptDecrypt(key.h,ptr(input),ULONG(input.size()),&info,nullptr,0,reinterpret_cast<PUCHAR>(out.data()),ULONG(out.size()),&written,0);
    if(!ok(status) || written!=ULONG(input.size())){Vault::wipe(out);return false;}
    return true;
}
}
namespace Vault {
void wipe(QByteArray &bytes){if(!bytes.isEmpty()) SecureZeroMemory(bytes.data(),size_t(bytes.size())); bytes.clear();}
bool encrypt(const QByteArray &password,const QByteArray &plain,QByteArray &out){
    wipe(out);
    QByteArray saltNonce(SaltSize+NonceSize,0);
    if(!random(saltNonce)) return false;
    QByteArray header=Magic+saltNonce,tag(TagSize,0),cipher;
    if(!transform(true,password,header,plain,tag,cipher)) return false;
    out=header+tag+cipher;return true;
}
bool decrypt(const QByteArray &password,const QByteArray &blob,QByteArray &out){
    wipe(out);
    if(blob.size()<=HeaderSize+TagSize || blob.size()>HeaderSize+TagSize+Limit || !blob.startsWith(Magic)) return false;
    QByteArray tag=blob.mid(HeaderSize,TagSize);
    return transform(false,password,blob.left(HeaderSize),blob.mid(HeaderSize+TagSize),tag,out);
}
int selfTest(){
    const QByteArray pw("synthetic-test-password"),text("[{\"secret\":\"synthetic-value\"}]");
    QByteArray a,b,plain;
    if(!encrypt(pw,text,a)||!encrypt(pw,text,b)||a==b||a.contains("synthetic-value")) return 1;
    if(!decrypt(pw,a,plain)||plain!=text) return 2;
    if(decrypt("wrong-password",a,plain)||!plain.isEmpty()) return 3;
    for(int i: {0,5,36,48,64,int(a.size()-1)}){
        QByteArray bad=a;bad[i]=char(bad.at(i)^1);
        if(decrypt(pw,bad,plain)||!plain.isEmpty()) return 4;
    }
    if(decrypt(pw,a.left(a.size()-1),plain)) return 5;
    wipe(plain);return 0;
}
}
