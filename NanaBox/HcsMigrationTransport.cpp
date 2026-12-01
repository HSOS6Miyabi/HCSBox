// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <winsock2.h>
#include <ws2tcpip.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include "HcsMigrationTransport.h"
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <algorithm>
#include <cstring>
#include <utility>
#include <chrono>
#pragma comment(lib,"ws2_32.lib")
#pragma comment(lib,"secur32.lib")
#pragma comment(lib,"crypt32.lib")
#pragma comment(lib,"advapi32.lib")

namespace NanaBox::HcsMigration
{
namespace
{
constexpr size_t MaxFrame=1024*1024,Chunk=16384,MaxCipher=256*1024;
[[noreturn]] void Fail(HRESULT code=E_ACCESSDENIED){throw winrt::hresult_error(code,L"Migration peer transport failed closed.");}
void Security(SECURITY_STATUS status){if(status!=SEC_E_OK)Fail(static_cast<HRESULT>(status));}
struct Socket
{
    SOCKET Value=INVALID_SOCKET;
    explicit Socket(SOCKET value=INVALID_SOCKET):Value(value){}
    ~Socket(){if(Value!=INVALID_SOCKET)::closesocket(Value);}
    Socket(Socket const&)=delete;Socket& operator=(Socket const&)=delete;
    void Cancel()noexcept{if(Value!=INVALID_SOCKET)::shutdown(Value,SD_BOTH);}
};
void SendAll(SOCKET socket,char const* bytes,size_t size)
{
    while(size){int done=::send(socket,bytes,static_cast<int>((std::min)(size,size_t(INT_MAX))),0);if(done<=0)Fail(HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED));bytes+=done;size-=done;}
}
void RequireAdministrator()
{
    SID_IDENTIFIER_AUTHORITY authority=SECURITY_NT_AUTHORITY;PSID sid=nullptr;
    if(!::AllocateAndInitializeSid(&authority,2,SECURITY_BUILTIN_DOMAIN_RID,DOMAIN_ALIAS_RID_ADMINS,0,0,0,0,0,0,&sid))Fail();
    BOOL member=FALSE;BOOL ok=::CheckTokenMembership(nullptr,sid,&member);::FreeSid(sid);if(!ok||!member)Fail();
}
std::string Sha256(PCCERT_CONTEXT certificate)
{
    BYTE hash[32];DWORD size=sizeof(hash);
    if(!::CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM,0,nullptr,certificate->pbCertEncoded,certificate->cbCertEncoded,hash,&size)||size!=sizeof(hash))Fail();
    char const* digits="0123456789abcdef";std::string result;result.reserve(64);
    for(auto byte:hash){result+=digits[byte>>4];result+=digits[byte&15];}return result;
}
struct Certificate
{
    PCCERT_CONTEXT Value=nullptr;
    ~Certificate(){if(Value)::CertFreeCertificateContext(Value);}
};
struct LocalBridgeCancellation
{
    virtual void CancelLocal()noexcept=0;
    virtual ~LocalBridgeCancellation()=default;
};
PCCERT_CONTEXT FindMachineCertificate(std::string const& pin)
{
    HCERTSTORE store=::CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,CERT_SYSTEM_STORE_LOCAL_MACHINE|CERT_STORE_READONLY_FLAG,L"MY");
    if(!store)Fail();PCCERT_CONTEXT current=nullptr,result=nullptr;
    try{while((current=::CertEnumCertificatesInStore(store,current))!=nullptr)if(Sha256(current)==pin){result=::CertDuplicateCertificateContext(current);break;}}
    catch(...){if(current)::CertFreeCertificateContext(current);::CertCloseStore(store,0);throw;}
    if(current)::CertFreeCertificateContext(current);::CertCloseStore(store,0);if(!result)Fail();return result;
}
void ValidateCertificate(PCCERT_CONTEXT certificate,std::string const& pin,bool server)
{
    if(!certificate||Sha256(certificate)!=pin||::CertVerifyTimeValidity(nullptr,certificate->pCertInfo)!=0)Fail();
    // Require an explicit TLS role EKU; an unconstrained/general-purpose cert is
    // not an administrative migration enrollment credential.
    DWORD size=0;if(!::CertGetEnhancedKeyUsage(certificate,0,nullptr,&size)||!size)Fail();
    std::vector<BYTE> storage(size);auto usage=reinterpret_cast<PCERT_ENHKEY_USAGE>(storage.data());
    if(!::CertGetEnhancedKeyUsage(certificate,0,usage,&size))Fail();
    char const* expected=server?szOID_PKIX_KP_SERVER_AUTH:szOID_PKIX_KP_CLIENT_AUTH;bool found=false;
    for(DWORD i=0;i<usage->cUsageIdentifier;++i)if(std::strcmp(usage->rgpszUsageIdentifier[i],expected)==0)found=true;
    if(!found)Fail();
}
}

struct AuthenticatedPeerChannel::Impl
{
    Socket Remote;
    PeerBinding const Scope;
    ChannelPurpose const Purpose;
    bool const Server;
    CredHandle Credential{};CtxtHandle Context{};
    bool HasCredential=false,HasContext=false;
    Certificate Local;
    SecPkgContext_StreamSizes Sizes{};
    std::vector<char> Cipher,Plain;
    std::mutex SendGate,ReceiveGate,RpcGate;
    std::mutex BridgeGate;
    std::weak_ptr<LocalBridgeCancellation> LocalBridge;
    std::atomic<bool> Stopped{false},BridgeClaimed{false};
    Impl(Socket& owned,PeerEnrollment const& enrollment,bool server,ChannelPurpose purpose):
        Remote(std::exchange(owned.Value,INVALID_SOCKET)),Scope(enrollment.Binding()),Purpose(purpose),Server(server)
    {
        SecInvalidateHandle(&Credential);SecInvalidateHandle(&Context);
        SOCKET socket=Remote.Value;
        RequireAdministrator();if(socket==INVALID_SOCKET)Fail(E_INVALIDARG);
        if(purpose!=ChannelPurpose::Control&&purpose!=ChannelPurpose::Memory)Fail(E_INVALIDARG);
        if(enrollment.Role()!=(server?"Destination":"Source"))Fail();
        DWORD timeout=120000;
        if(::setsockopt(socket,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout))||
            ::setsockopt(socket,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout)))Fail();
        if(!::SetHandleInformation(reinterpret_cast<HANDLE>(socket),HANDLE_FLAG_INHERIT,0))Fail();
        WSAPROTOCOL_INFOW protocol{};int protocolSize=sizeof(protocol);
        if(::getsockopt(socket,SOL_SOCKET,SO_PROTOCOL_INFOW,reinterpret_cast<char*>(&protocol),&protocolSize)||
            protocol.iSocketType!=SOCK_STREAM||protocol.iProtocol!=IPPROTO_TCP)Fail();
        sockaddr_storage peer{};int length=sizeof(peer);
        if(::getpeername(socket,reinterpret_cast<sockaddr*>(&peer),&length)||
            (peer.ss_family!=AF_INET&&peer.ss_family!=AF_INET6))Fail();
        Local.Value=FindMachineCertificate(enrollment.LocalCertificateSha256());
        ValidateCertificate(Local.Value,enrollment.LocalCertificateSha256(),server);
        SCHANNEL_CRED credentials{};credentials.dwVersion=SCHANNEL_CRED_VERSION;
        credentials.cCreds=1;credentials.paCred=&Local.Value;
        credentials.grbitEnabledProtocols=server?SP_PROT_TLS1_2_SERVER:SP_PROT_TLS1_2_CLIENT;
        credentials.dwFlags=SCH_CRED_NO_DEFAULT_CREDS|SCH_CRED_MANUAL_CRED_VALIDATION|SCH_USE_STRONG_CRYPTO;
        if(server)credentials.dwFlags|=SCH_CRED_NO_SYSTEM_MAPPER;
        TimeStamp expiry{};
        Security(::AcquireCredentialsHandleW(nullptr,const_cast<wchar_t*>(UNISP_NAME_W),server?SECPKG_CRED_INBOUND:SECPKG_CRED_OUTBOUND,
            nullptr,&credentials,nullptr,nullptr,&Credential,&expiry));HasCredential=true;
        try
        {
            Handshake();Certificate remote;Security(::QueryContextAttributesW(&Context,SECPKG_ATTR_REMOTE_CERT_CONTEXT,&remote.Value));
            ValidateCertificate(remote.Value,enrollment.RemoteCertificateSha256(),!server);
            SecPkgContext_ConnectionInfo negotiated{};
            Security(::QueryContextAttributesW(&Context,SECPKG_ATTR_CONNECTION_INFO,&negotiated));
            auto expectedProtocol=static_cast<DWORD>(server?SP_PROT_TLS1_2_SERVER:SP_PROT_TLS1_2_CLIENT);
            if(negotiated.dwProtocol!=expectedProtocol||negotiated.dwCipherStrength<128)Fail();
            Security(::QueryContextAttributesW(&Context,SECPKG_ATTR_STREAM_SIZES,&Sizes));
            if(!Sizes.cbMaximumMessage||Sizes.cbMaximumMessage>MaxCipher||Sizes.cbHeader+Sizes.cbTrailer>MaxCipher)Fail();
            // This exchange is encrypted and only starts after pin verification.
            // Distinct sender roles defeat same-role/reflection; purpose prevents
            // a valid control connection being substituted as a memory stream.
            Json hello={{"Version",1},{"Binding",Scope.Describe()},{"Role",server?"Destination":"Source"},
                {"Purpose",purpose==ChannelPurpose::Control?"Control":"Memory"}};
            SendFrame(hello.dump());auto reply=Json::parse(ReadFrame());
            hello["Role"]=server?"Source":"Destination";if(reply!=hello)Fail();
            // Each protected enrollment can authorize one channel per purpose
            // across process restarts. Wait for both durable claims before any
            // caller can obtain the channel or start forwarding source memory.
            enrollment.ClaimChannel(purpose==ChannelPurpose::Control?"Control":"Memory");
            Json ready={{"Version",1},{"State","ClaimReady"},{"Binding",Scope.Describe()},
                {"Purpose",purpose==ChannelPurpose::Control?"Control":"Memory"}};
            SendFrame(ready.dump());if(Json::parse(ReadFrame())!=ready)Fail();
        }
        catch(...){Cleanup();throw;}
    }
    ~Impl(){Remote.Cancel();Cleanup();}
    void Cleanup()noexcept
    {
        if(HasContext){::DeleteSecurityContext(&Context);HasContext=false;}
        if(HasCredential){::FreeCredentialsHandle(&Credential);HasCredential=false;}
    }
    void ReadCipher()
    {
        if(Stopped||Cipher.size()>=MaxCipher)Fail();char bytes[Chunk];int count=::recv(Remote.Value,bytes,sizeof(bytes),0);
        // An unauthenticated TCP EOF is TLS truncation, never a graceful EOF.
        if(count<=0)Fail(HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED));Cipher.insert(Cipher.end(),bytes,bytes+count);
    }
    void KeepExtra(SecBuffer const* buffers,size_t count)
    {
        size_t extra=0;for(size_t i=0;i<count;++i)if(buffers[i].BufferType==SECBUFFER_EXTRA)extra=buffers[i].cbBuffer;
        if(extra>Cipher.size())Fail();if(extra)Cipher.erase(Cipher.begin(),Cipher.end()-extra);else Cipher.clear();
    }
    void Handshake()
    {
        bool first=true;
        auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
        for(unsigned steps=0;steps<512;++steps)
        {
            if(std::chrono::steady_clock::now()>=deadline)Fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if((Server||!first)&&Cipher.empty())ReadCipher();
            SecBuffer in[2]={{static_cast<ULONG>(Cipher.size()),SECBUFFER_TOKEN,Cipher.data()},{0,SECBUFFER_EMPTY,nullptr}};
            SecBufferDesc input={SECBUFFER_VERSION,2,in};
            SecBuffer out={0,SECBUFFER_TOKEN,nullptr};SecBufferDesc output={SECBUFFER_VERSION,1,&out};
            ULONG flags=0;TimeStamp expiry{};SECURITY_STATUS status;
            if(Server)status=::AcceptSecurityContext(&Credential,HasContext?&Context:nullptr,&input,
                ASC_REQ_STREAM|ASC_REQ_CONFIDENTIALITY|ASC_REQ_REPLAY_DETECT|ASC_REQ_SEQUENCE_DETECT|ASC_REQ_MUTUAL_AUTH|ASC_REQ_ALLOCATE_MEMORY,
                SECURITY_NATIVE_DREP,&Context,&output,&flags,&expiry);
            else status=::InitializeSecurityContextW(&Credential,HasContext?&Context:nullptr,nullptr,
                ISC_REQ_STREAM|ISC_REQ_CONFIDENTIALITY|ISC_REQ_REPLAY_DETECT|ISC_REQ_SEQUENCE_DETECT|ISC_REQ_MANUAL_CRED_VALIDATION|ISC_REQ_USE_SUPPLIED_CREDS|ISC_REQ_ALLOCATE_MEMORY,
                0,SECURITY_NATIVE_DREP,first?nullptr:&input,0,&Context,&output,&flags,&expiry);
            if(SecIsValidHandle(&Context))HasContext=true;
            // SSPI output is always freed, also when send fails.
            try{if(out.pvBuffer&&out.cbBuffer)SendAll(Remote.Value,static_cast<char*>(out.pvBuffer),out.cbBuffer);}
            catch(...){if(out.pvBuffer)::FreeContextBuffer(out.pvBuffer);throw;}
            if(out.pvBuffer)::FreeContextBuffer(out.pvBuffer);
            if(status==SEC_E_INCOMPLETE_MESSAGE){ReadCipher();continue;}
            if(status!=SEC_E_OK&&status!=SEC_I_CONTINUE_NEEDED)Fail(static_cast<HRESULT>(status));
            if(!first||Server)KeepExtra(in,2);first=false;
            if(status==SEC_E_OK)
            {
                ULONG required=Server?ASC_RET_CONFIDENTIALITY|ASC_RET_STREAM:ISC_RET_CONFIDENTIALITY|ISC_RET_STREAM;
                if((flags&required)!=required)Fail();return;
            }
        }
        Fail();
    }
    void WritePlain(char const* bytes,size_t count)
    {
        while(count)
        {
            if(Stopped)Fail();ULONG take=static_cast<ULONG>((std::min)(count,size_t(Sizes.cbMaximumMessage)));
            std::vector<char> record(size_t(Sizes.cbHeader)+take+Sizes.cbTrailer);
            std::memcpy(record.data()+Sizes.cbHeader,bytes,take);
            SecBuffer buffers[4]={{Sizes.cbHeader,SECBUFFER_STREAM_HEADER,record.data()},
                {take,SECBUFFER_DATA,record.data()+Sizes.cbHeader},
                {Sizes.cbTrailer,SECBUFFER_STREAM_TRAILER,record.data()+Sizes.cbHeader+take},{0,SECBUFFER_EMPTY,nullptr}};
            SecBufferDesc message={SECBUFFER_VERSION,4,buffers};Security(::EncryptMessage(&Context,0,&message,0));
            for(unsigned i=0;i<3;++i)SendAll(Remote.Value,static_cast<char const*>(buffers[i].pvBuffer),buffers[i].cbBuffer);
            bytes+=take;count-=take;
        }
    }
    void ReadPlain(char* bytes,size_t count)
    {
        while(count)
        {
            if(Stopped)Fail();
            if(!Plain.empty())
            {
                auto take=(std::min)(count,Plain.size());std::memcpy(bytes,Plain.data(),take);
                Plain.erase(Plain.begin(),Plain.begin()+take);bytes+=take;count-=take;continue;
            }
            if(Cipher.empty())ReadCipher();
            SecBuffer buffers[4]={{static_cast<ULONG>(Cipher.size()),SECBUFFER_DATA,Cipher.data()},
                {0,SECBUFFER_EMPTY,nullptr},{0,SECBUFFER_EMPTY,nullptr},{0,SECBUFFER_EMPTY,nullptr}};
            SecBufferDesc message={SECBUFFER_VERSION,4,buffers};auto status=::DecryptMessage(&Context,&message,0,nullptr);
            if(status==SEC_E_INCOMPLETE_MESSAGE){ReadCipher();continue;}
            // Renegotiation and close_notify in the middle of an application
            // frame fail closed. EOF is an explicit encrypted memory frame.
            Security(status);
            for(auto const& buffer:buffers)if(buffer.BufferType==SECBUFFER_DATA&&buffer.cbBuffer)
            {
                auto data=static_cast<char const*>(buffer.pvBuffer);Plain.insert(Plain.end(),data,data+buffer.cbBuffer);
            }
            if(Plain.size()>MaxCipher)Fail();KeepExtra(buffers,4);
        }
    }
    void SendFrame(std::string const& value)
    {
        if(value.empty()||value.size()>MaxFrame)Fail(E_INVALIDARG);std::lock_guard lock(SendGate);
        uint32_t size=htonl(static_cast<uint32_t>(value.size()));WritePlain(reinterpret_cast<char*>(&size),sizeof(size));WritePlain(value.data(),value.size());
    }
    std::string ReadFrame()
    {
        std::lock_guard lock(ReceiveGate);uint32_t wire=0;ReadPlain(reinterpret_cast<char*>(&wire),sizeof(wire));auto count=ntohl(wire);
        if(!count||count>MaxFrame)Fail();std::string result(count,'\0');ReadPlain(result.data(),count);return result;
    }
};

AuthenticatedPeerChannel::AuthenticatedPeerChannel(std::unique_ptr<Impl> state):State(std::move(state)){}
AuthenticatedPeerChannel::~AuthenticatedPeerChannel()=default;
std::shared_ptr<AuthenticatedPeerChannel> AuthenticatedPeerChannel::Connect(SOCKET socket,PeerEnrollment const& enrollment,ChannelPurpose purpose)
{Socket owned(socket);auto state=std::make_unique<Impl>(owned,enrollment,false,purpose);return std::shared_ptr<AuthenticatedPeerChannel>(new AuthenticatedPeerChannel(std::move(state)));}
std::shared_ptr<AuthenticatedPeerChannel> AuthenticatedPeerChannel::Accept(SOCKET socket,PeerEnrollment const& enrollment,ChannelPurpose purpose)
{Socket owned(socket);auto state=std::make_unique<Impl>(owned,enrollment,true,purpose);return std::shared_ptr<AuthenticatedPeerChannel>(new AuthenticatedPeerChannel(std::move(state)));}
PeerBinding const& AuthenticatedPeerChannel::Binding()const noexcept{return State->Scope;}
void AuthenticatedPeerChannel::Cancel()noexcept
{
    State->Stopped=true;State->Remote.Cancel();
    std::shared_ptr<LocalBridgeCancellation> local;
    {std::lock_guard lock(State->BridgeGate);local=State->LocalBridge.lock();}
    // Do not hold BridgeGate while releasing this strong reference: last-owner
    // bridge teardown calls Cancel again before it joins the pump threads.
    if(local)local->CancelLocal();
}
void AuthenticatedPeerChannel::SendControl(Json const& value)
{if(State->Purpose!=ChannelPurpose::Control)Fail();try{State->SendFrame(value.dump());}catch(...){Cancel();throw;}}
Json AuthenticatedPeerChannel::ReceiveControl()
{if(State->Purpose!=ChannelPurpose::Control)Fail();try{return Json::parse(State->ReadFrame());}catch(...){Cancel();throw;}}
Json AuthenticatedPeerChannel::RoundTrip(Json const& value)
{std::lock_guard lock(State->RpcGate);SendControl(value);return ReceiveControl();}

LocalHcsSocket AuthenticatedPeerChannel::OpenHcsDataBridge()
{
    if(State->Purpose!=ChannelPurpose::Memory||State->Stopped||State->BridgeClaimed.exchange(true))Fail();
    // Only the local pair is plaintext. No remote or Schannel ciphertext socket
    // can escape through LocalHcsSocket, including on partial construction.
    struct Bridge : LocalBridgeCancellation
    {
        std::shared_ptr<AuthenticatedPeerChannel> Channel;
        Socket Hcs,Pump;std::thread Out,In;
        Bridge(std::shared_ptr<AuthenticatedPeerChannel> c):Channel(std::move(c)){}
        void CancelLocal()noexcept override{Pump.Cancel();Hcs.Cancel();}
        void Stop()noexcept
        {
            // A pump thread must not acquire a strong bridge reference through
            // Channel::Cancel: releasing the last one there would join itself.
            Channel->State->Stopped=true;Channel->State->Remote.Cancel();CancelLocal();
        }
        ~Bridge(){Stop();if(Out.joinable())Out.join();if(In.joinable())In.join();}
    };
    auto bridge=std::make_shared<Bridge>(shared_from_this());
    try
    {
        Socket listener(::WSASocketW(AF_INET,SOCK_STREAM,IPPROTO_TCP,nullptr,0,WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT));if(listener.Value==INVALID_SOCKET)Fail();
        BOOL exclusive=TRUE;if(::setsockopt(listener.Value,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&exclusive),sizeof(exclusive)))Fail();
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if(::bind(listener.Value,reinterpret_cast<sockaddr*>(&address),sizeof(address))||::listen(listener.Value,1))Fail();
        int size=sizeof(address);if(::getsockname(listener.Value,reinterpret_cast<sockaddr*>(&address),&size))Fail();
        bridge->Hcs.Value=::WSASocketW(AF_INET,SOCK_STREAM,IPPROTO_TCP,nullptr,0,WSA_FLAG_OVERLAPPED|WSA_FLAG_NO_HANDLE_INHERIT);if(bridge->Hcs.Value==INVALID_SOCKET)Fail();
        if(::connect(bridge->Hcs.Value,reinterpret_cast<sockaddr*>(&address),sizeof(address)))Fail();
        sockaddr_in accepted{},origin{};int acceptedSize=sizeof(accepted),originSize=sizeof(origin);
        bridge->Pump.Value=::accept(listener.Value,reinterpret_cast<sockaddr*>(&accepted),&acceptedSize);
        if(bridge->Pump.Value==INVALID_SOCKET||::getsockname(bridge->Hcs.Value,reinterpret_cast<sockaddr*>(&origin),&originSize)||
            accepted.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)||accepted.sin_port!=origin.sin_port)Fail();
        for(auto socket:{bridge->Hcs.Value,bridge->Pump.Value})if(!::SetHandleInformation(reinterpret_cast<HANDLE>(socket),HANDLE_FLAG_INHERIT,0))Fail();
        {std::lock_guard lock(State->BridgeGate);State->LocalBridge=bridge;}
        if(State->Stopped){bridge->CancelLocal();Fail();}
        // Capturing a raw pointer is intentional: the lifetime destructor stops
        // and joins both threads before destroying any socket or Channel.
        auto state=bridge.get();
        bridge->Out=std::thread([state]
        {
            try
            {
                char bytes[Chunk];for(;;)
                {
                    int count=::recv(state->Pump.Value,bytes,sizeof(bytes),0);if(count<0)Fail();
                    if(!count){state->Channel->State->SendFrame(std::string(1,'\2'));break;}
                    std::string frame(1,'\1');frame.append(bytes,count);state->Channel->State->SendFrame(frame);
                }
            }
            catch(...){state->Stop();}
        });
        bridge->In=std::thread([state]
        {
            try
            {
                for(;;)
                {
                    auto frame=state->Channel->State->ReadFrame();
                    if(frame.size()==1&&frame[0]=='\2'){::shutdown(state->Pump.Value,SD_SEND);break;}
                    if(frame[0]!='\1'||frame.size()<2||frame.size()>Chunk+1)Fail();
                    SendAll(state->Pump.Value,frame.data()+1,frame.size()-1);
                }
            }
            catch(...){state->Stop();}
        });
        return {reinterpret_cast<HANDLE>(bridge->Hcs.Value),bridge};
    }
    catch(...){Cancel();throw;}
}
}
