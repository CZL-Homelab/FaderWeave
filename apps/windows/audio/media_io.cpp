// SPDX-License-Identifier: AGPL-3.0-only
#include "media_io.hpp"
#include "local_path.hpp"
#include <shobjidl.h>
#include <shlwapi.h>
#include <winhttp.h>

namespace fw::media {
bool directUrl(std::wstring_view url) noexcept {
    if (!url.starts_with(L"https://") || url.size()>2048) return false;
    for (auto c:url) if (c<33 || c>126 || c==L'\\' || c==L'#' || c==L'@') return false;
    const auto slash=url.find(L'/',8);
    if (slash==url.npos || slash+1>=url.size() || slash>261) return false;
    const auto host=url.substr(8,slash-8);
    if (host.find(L'.')==host.npos) return false;
    unsigned count=0;
    wchar_t previous=0;
    for (auto c:host) {
        if (c==L'.') {
            if (!count || previous==L'-') return false;
            count=0;
        } else {
            if (!((c>=L'a' && c<=L'z') || (c>=L'A' && c<=L'Z') || (c>=L'0' && c<=L'9') ||
                (c==L'-' && count))) return false;
            if (++count>63) return false;
        }
        previous=c;
    }
    return count && previous!=L'-';
}

std::wstring approve(HWND owner, unsigned slot, bool zh, std::wstring_view url) noexcept try {
    if (!owner || !IsWindowVisible(owner) || IsIconic(owner) || GetForegroundWindow()!=owner) return {};
    const auto title=(zh ? L"织声台 · 播放至输入 " : L"FaderWeave · Play into input ")+std::to_wstring(slot);
    if (!url.empty()) {
        if (!directUrl(url)) return {};
        const std::wstring host(url.substr(8,url.find(L'/',8)-8));
        const auto message=(zh ? L"从以下主机下载音频并按该输入的接线播放？\n\n" :
            L"Download audio from this host and play through the input's current routing?\n\n")+host+
            (zh ? L"\n\n已接通的输出和录音可能包含此音频。" : L"\n\nOpen outputs and recordings may include this audio.");
        if (MessageBoxW(owner,message.c_str(),title.c_str(),MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return {};
        return std::wstring(url);
    }
    ComPtr<IFileOpenDialog> dialog;
    require(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)));
    FILEOPENDIALOGOPTIONS flags{};
    require(dialog->GetOptions(&flags));
    require(dialog->SetOptions(flags|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_FILEMUSTEXIST|
        FOS_DONTADDTORECENT|FOS_NOCHANGEDIR|FOS_NODEREFERENCELINKS));
    const COMDLG_FILTERSPEC type{L"WAV · MP3 · FLAC",L"*.wav;*.mp3;*.flac"};
    require(dialog->SetFileTypes(1,&type));
    require(dialog->SetTitle(title.c_str()));
    require(dialog->SetOkButtonLabel(zh ? L"播放到混音" : L"Play into mix"));
    require(dialog->Show(owner));
    ComPtr<IShellItem> item;
    require(dialog->GetResult(&item));
    struct Path { PWSTR name{}; ~Path(){ CoTaskMemFree(name); } } path;
    require(item->GetDisplayName(SIGDN_FILESYSPATH,&path.name));
    if (path.name) return path.name;
    return {};
} catch (...) { return {}; }

ComPtr<IStream> local(const std::wstring& path) {
    local_file::Directory parent, file;
    std::wstring name;
    if (!local_file::localPath(path,name,parent)) throw Fault::device;
    const auto dot=name.find_last_of(L'.');
    if (dot==name.npos) throw Fault::format;
    const auto* extension=name.c_str()+dot;
    if (_wcsicmp(extension,L".wav") && _wcsicmp(extension,L".mp3") && _wcsicmp(extension,L".flac"))
        throw Fault::format;
    file.handle=CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (file.handle==INVALID_HANDLE_VALUE || !local_file::matches(file.handle,name,false)) throw Fault::device;
    ComPtr<IStream> stream;
    require(SHCreateStreamOnFileEx(name.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream));
    return stream;
}

namespace net {
struct Http {
    HINTERNET value{};
    ~Http() { if (value) WinHttpCloseHandle(value); }
};
struct Transfer {
    Handle signal{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    DWORD event=0, bytes=0;
    std::array<unsigned char,65536> buffer{};
    static void CALLBACK complete(HINTERNET, DWORD_PTR context, DWORD status, void*, DWORD count) noexcept {
        auto* item=reinterpret_cast<Transfer*>(context);
        if (!item) return;
        // WinHTTP owns any in-flight read buffer until the final callback.
        // A timeout or stop can release the player immediately.
        if (status==WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) { delete item; return; }
        if (status==WINHTTP_CALLBACK_STATUS_HANDLE_CREATED) return;
        item->event=status;
        item->bytes=count;
        SetEvent(item->signal.get());
    }
};
void check(bool ok) { if (!ok) throw Fault::stream; }
} // namespace net

ComPtr<IStream> download(std::wstring_view url, const std::atomic<MediaState>& state) {
    using net::check;
    check(directUrl(url) && state==MediaState::loading);
    const auto slash=url.find(L'/',8);
    const std::wstring host(url.substr(8,slash-8)), path(url.substr(slash));
    net::Http agent{WinHttpOpen(L"FaderWeave",WINHTTP_ACCESS_TYPE_NO_PROXY,WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC)};
    check(agent.value && WinHttpSetTimeouts(agent.value,4000,5000,5000,8000));
    net::Http connection{WinHttpConnect(agent.value,host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0)};
    check(connection.value!=nullptr);
    net::Http request{WinHttpOpenRequest(connection.value,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
    DWORD disabled=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_AUTHENTICATION;
    check(request.value && WinHttpSetOption(request.value,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)));
    auto owner=std::make_unique<net::Transfer>();
    auto context=reinterpret_cast<DWORD_PTR>(owner.get());
    check(owner->signal.get() && WinHttpSetOption(request.value,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context)));
    const auto flags=WINHTTP_CALLBACK_FLAG_HANDLES|WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE|
        WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE|WINHTTP_CALLBACK_FLAG_READ_COMPLETE|WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
    check(WinHttpSetStatusCallback(request.value,net::Transfer::complete,flags,0)!=WINHTTP_INVALID_STATUS_CALLBACK);
    auto* transfer=owner.release();
    const auto until=GetTickCount64()+60000;
    const auto await=[&](BOOL initiated, DWORD expected) {
        check(initiated!=FALSE);
        while (state!=MediaState::stopping && GetTickCount64()<until) {
            const auto wait=WaitForSingleObject(transfer->signal.get(),50);
            if (wait==WAIT_OBJECT_0 && transfer->event==expected) return;
            check(wait==WAIT_TIMEOUT);
        }
        throw Fault::stream;
    };
    check(state==MediaState::loading);
    await(WinHttpSendRequest(request.value,nullptr,0,nullptr,0,0,context),WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
    await(WinHttpReceiveResponse(request.value,nullptr),WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
    DWORD status=0, size=sizeof(status);
    check(WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        nullptr,&status,&size,nullptr) && status==200);
    DWORD length=0;
    size=sizeof(length);
    const bool known=WinHttpQueryHeaders(request.value,WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
        nullptr,&length,&size,nullptr)!=FALSE;
    check((!known && GetLastError()==ERROR_WINHTTP_HEADER_NOT_FOUND) ||
        (known && length>0 && length<=DownloadBudget::limit));
    DownloadBudget budget{known ? length : 0};
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(nullptr,0));
    check(stream.Get()!=nullptr);
    for (;;) {
        check(state==MediaState::loading);
        await(WinHttpReadData(request.value,transfer->buffer.data(),static_cast<DWORD>(transfer->buffer.size()),nullptr),
            WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        const auto n=transfer->bytes;
        if (!n) break;
        check(n<=transfer->buffer.size() && budget.accept(n));
        ULONG written=0;
        require(stream->Write(transfer->buffer.data(),n,&written));
        check(n==written);
    }
    check(budget.complete());
    require(stream->Seek({},STREAM_SEEK_SET,nullptr));
    return stream;
}
} // namespace fw::media
