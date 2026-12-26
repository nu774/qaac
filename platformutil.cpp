#include "platformutil.h"
#include "util.h"
#include "strutil.h"
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/mman.h>
#endif

namespace platform {
#ifdef _WIN32
    void throw_error(const std::string &msg, DWORD code)
    {
        LPWSTR pszMsg = 0;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                       FORMAT_MESSAGE_FROM_SYSTEM,
                       0,
                       code,
                       MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                       (LPWSTR)&pszMsg,
                       0,
                       0);
        std::string ss;
        if (pszMsg) {
            strutil::squeeze(pszMsg, L"\r\n");
            ss = strutil::format("%s: %s", msg.c_str(),
                                 strutil::w2us(pszMsg).c_str());
            LocalFree(pszMsg);
        }
        else if (code < 0xfe00)
            ss = strutil::format("%d: %s", code, msg.c_str());
        else
            ss = strutil::format("%08x: %s", code, msg.c_str());
        throw std::runtime_error(ss);
    }

    FILE *tmpfile(const std::string &prefix)
    {
        std::wstring sprefix =
            strutil::format(L"%s.%d.", strutil::us2w(prefix).c_str(),
                            GetCurrentProcessId());
        wchar_t *tmpname = _wtempnam(0, sprefix.c_str());
        std::shared_ptr<wchar_t> tmpname_p(tmpname, std::free);
        std::string utmpname = strutil::w2us(tmpname);
        HANDLE fh = CreateFileW(prefixed_path(tmpname).c_str(),
                                GENERIC_READ | GENERIC_WRITE,
                                0, 0, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_TEMPORARY |
                                FILE_FLAG_DELETE_ON_CLOSE,
                                0);
        if (fh == INVALID_HANDLE_VALUE)
            throw_error(utmpname, GetLastError());
        int fd = _open_osfhandle(reinterpret_cast<intptr_t>(fh),
                _O_BINARY|_O_RDWR);
        if (fd == -1) {
            CloseHandle(fh);
            util::throw_crt_error("platform::tmpfile: open_osfhandle()");
        }
        FILE *fp = _fdopen(fd, "w+");
        if (!fp) {
            _close(fd);
            util::throw_crt_error("platform::tmpfile: _fdopen()");
        }
        return fp;
    }

    char *load_with_mmap(const std::string &path, uint64_t *size)
    {
        std::wstring fullpath = prefixed_path(strutil::us2w(path).c_str());
        HANDLE hFile = CreateFileW(fullpath.c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
        if (hFile == INVALID_HANDLE_VALUE)
            throw_error(path, GetLastError());
        DWORD sizeHi, sizeLo;
        sizeLo = GetFileSize(hFile, &sizeHi);
        *size = (static_cast<uint64_t>(sizeHi) << 32) | sizeLo;
        HANDLE hMap = CreateFileMappingW(hFile, 0, PAGE_READONLY, 0, 0, 0);
        DWORD err = GetLastError();
        CloseHandle(hFile);
        if (!hMap) throw_error("CreateFileMapping", err);
        char *view =
            reinterpret_cast<char*>( MapViewOfFile(hMap, FILE_MAP_READ,
                                                   0, 0, 0));
        CloseHandle(hMap);
        return view;
    }

    int create_named_pipe(const std::string &path)
    {
        std::wstring wpath = strutil::us2w(path);
        HANDLE fh = CreateNamedPipeW(wpath.c_str(),
                                     PIPE_ACCESS_OUTBOUND,
                                     PIPE_TYPE_BYTE | PIPE_WAIT,
                                     1, 0, 0, 0, 0);
        if (fh == INVALID_HANDLE_VALUE)
            throw_error(path, GetLastError());
        ConnectNamedPipe(fh, 0);
        return _open_osfhandle(reinterpret_cast<intptr_t>(fh),
                               _O_WRONLY | _O_BINARY);
    }

    std::string get_dll_version_for_locale(HMODULE hDll, WORD langid)
    {
        HRSRC hRes = FindResourceExW(hDll,
                                     RT_VERSION,
                                     MAKEINTRESOURCEW(VS_VERSION_INFO),
                                     langid);
        if (!hRes)
            platform::throw_error("FindResourceExW", GetLastError());
        std::string data;
        {
            DWORD cbres = SizeofResource(hDll, hRes);
            HGLOBAL hMem = LoadResource(hDll, hRes);
            if (hMem) {
                char *pc = static_cast<char*>(LockResource(hMem));
                if (cbres && pc)
                    data.assign(pc, cbres);
                FreeResource(hMem);
            }
        }
        // find dwSignature of VS_FIXEDFILEINFO
        size_t pos = data.find("\xbd\x04\xef\xfe");
        if (pos != std::string::npos) {
            VS_FIXEDFILEINFO vfi;
            std::memcpy(&vfi, data.c_str() + pos, sizeof vfi);
            WORD v[4];
            v[0] = HIWORD(vfi.dwFileVersionMS);
            v[1] = LOWORD(vfi.dwFileVersionMS);
            v[2] = HIWORD(vfi.dwFileVersionLS);
            v[3] = LOWORD(vfi.dwFileVersionLS);
            return strutil::format("%u.%u.%u.%u", v[0],v[1],v[2],v[3]);
        }
        return "";
    }

    bool is_same_file(int fda, int fdb)
    {
        HANDLE ha = get_handle(fda), hb = get_handle(fdb);
        BY_HANDLE_FILE_INFORMATION bhfia, bhfib;

        if (!GetFileInformationByHandle(ha, &bhfia)) return false;
        if (!GetFileInformationByHandle(hb, &bhfib)) return false;
        return bhfia.dwVolumeSerialNumber == bhfib.dwVolumeSerialNumber
            && bhfia.nFileIndexHigh == bhfib.nFileIndexHigh
            && bhfia.nFileIndexLow == bhfib.nFileIndexLow;
    }
#else
    FILE *tmpfile(const std::string &prefix)
    {
        std::string dir = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
        std::string tmpl = dir + "/" + prefix + ".XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back(0);
        int fd = mkstemp(buf.data());
        if (fd == -1)
            util::throw_crt_error("platform::tmpfile: mkstemp()");
        unlink(buf.data());
        FILE *fp = fdopen(fd, "w+");
        if (!fp) {
            close(fd);
            util::throw_crt_error("platform::tmpfile: fdopen()");
        }
        return fp;
    }

    char *load_with_mmap(const std::string &path, uint64_t *size)
    {
        int fd = open(path.c_str(), O_RDONLY);
        if (fd == -1)
            util::throw_crt_error(path);
        struct stat st;
        if (fstat(fd, &st) != 0) {
            close(fd);
            util::throw_crt_error(path);
        }
        *size = static_cast<uint64_t>(st.st_size);
        void *view = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (view == MAP_FAILED)
            util::throw_crt_error(path);
        return static_cast<char*>(view);
    }

    int create_named_pipe(const std::string &)
    {
        throw std::runtime_error("create_named_pipe: not implemented");
    }

    bool is_same_file(int fda, int fdb)
    {
        struct stat sta, stb;
        if (fstat(fda, &sta) != 0) return false;
        if (fstat(fdb, &stb) != 0) return false;
        return sta.st_dev == stb.st_dev && sta.st_ino == stb.st_ino;
    }

    static int open_console_input()
    {
        /*
         * Reading from (or configuring) the terminal in background results
         * in SIGTTIN/SIGTTOU, which stops the process.
         */
        if (isatty(STDIN_FILENO)) {
            pid_t pgrp = tcgetpgrp(STDIN_FILENO);
            return pgrp == -1 || pgrp == getpgrp() ? STDIN_FILENO : -1;
        }
        const char *name = "/dev/tty";
#ifdef __APPLE__
        /* poll() doesn't support /dev/tty on macOS. Prefer the real name */
        if (isatty(STDERR_FILENO) && ttyname(STDERR_FILENO))
            name = ttyname(STDERR_FILENO);
#endif
        int fd = open(name, O_RDONLY | O_NOCTTY | O_CLOEXEC);
        if (fd != -1 && tcgetpgrp(fd) != getpgrp()) {
            close(fd);
            fd = -1;
        }
        return fd;
    }

    int console_input_fd()
    {
        static const int fd = open_console_input();
        return fd;
    }
#endif
}
