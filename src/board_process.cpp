#include "board_process.h"
#include "board_tools.h"
namespace cf::board {
namespace {
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = nullptr;
    }
};
struct Pipe {
    Handle read, write;
    explicit Pipe(SECURITY_ATTRIBUTES& sa) {
        if (!CreatePipe(&read.value, &write.value, &sa, 65536) ||
            !SetHandleInformation(read.value, HANDLE_FLAG_INHERIT, 0))
            throw std::runtime_error("无法连接媒体组件");
    }
    template <class Callback> bool drain(Callback consume) {
        bool dataReady = false;
        for (int i = 0; i < 32; ++i) {
            DWORD n{};
            if (!PeekNamedPipe(read.value, nullptr, 0, nullptr, &n, nullptr) || !n)
                break;
            char buf[16384];
            if (!ReadFile(read.value, buf, min<DWORD>(sizeof(buf), n), &n, nullptr) || !n)
                break;
            consume(std::string_view(buf, n));
            dataReady = true;
        }
        return dataReady;
    }
};
wstring quoted(const wstring& word) {
    if (word.find(L'\0') != wstring::npos)
        throw std::runtime_error("媒体参数无效");
    wstring out = L"\"";
    size_t backslashes = 0;
    for (auto c : word) {
        if (c == L'\\') {
            ++backslashes;
        } else {
            out.append(c == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
            backslashes = 0;
            out += c;
        }
    }
    out.append(2 * backslashes, L'\\');
    return out + L"\"";
}
struct Inheritance {
    vector<BYTE> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    explicit Inheritance(HANDLE (&handles)[3]) {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        bytes.resize(size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
            throw std::runtime_error("无法隔离媒体组件");
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr,
                                       nullptr)) {
            DeleteProcThreadAttributeList(list);
            throw std::runtime_error("无法隔离媒体句柄");
        }
    }
    ~Inheritance() { DeleteProcThreadAttributeList(list); }
};
} // namespace

fs::path tool(const string& name) {
    if (name != "ffmpeg" && name != "ffprobe" && name != "yt-dlp")
        throw std::runtime_error("未知的媒体组件");
    const auto exe = wide(name) + L".exe";
    auto available = [&](const fs::path& dir) {
        std::error_code ec;
        return dir.is_absolute() && dir.root_name().native().size() == 2 && fs::is_regular_file(dir / exe, ec);
    };
    auto managed = data() / "Tools" / (name == "yt-dlp" ? "links" : "video");
    if (available(managed) && verifiedTool(managed / exe))
        return managed / exe;
    // Do not let the current working directory or a dropped file provide an executable.
    wstring paths(32768, 0);
    auto length = GetEnvironmentVariableW(L"PATH", paths.data(), DWORD(paths.size()));
    if (length && length < paths.size()) {
        paths.resize(length);
        for (size_t begin = 0; begin < length;) {
            auto end = paths.find(L';', begin);
            auto dir = paths.substr(begin, end - begin);
            if (dir.size() > 1 && dir.front() == L'"' && dir.back() == L'"')
                dir = dir.substr(1, dir.size() - 2);
            std::error_code ec;
            if (available(dir) && !fs::equivalent(fs::path(dir), managed, ec))
                return fs::path(dir) / exe;
            if (end == wstring::npos)
                break;
            begin = end + 1;
        }
    }
    return {};
}
ProcessResult runTool(const fs::path& exe, const vector<wstring>& args, std::stop_token stop, size_t limit,
                      unsigned timeoutSec, const std::function<void(const string&)>& onLine) {
    if (stop.stop_requested())
        throw std::runtime_error("已取消");
    if (exe.empty() || !exe.is_absolute())
        throw std::runtime_error("需要先准备媒体组件");
    auto command = quoted(exe.native());
    for (const auto& arg : args)
        command += L" " + quoted(arg);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Pipe output(sa), error(sa);
    Handle null, job, process, thread;
    null.value =
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    job.value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (null.value == INVALID_HANDLE_VALUE || !job.value ||
        !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error("无法初始化媒体任务");
    HANDLE shared[]{null.value, output.write.value, error.write.value};
    Inheritance attrs(shared);
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof(info);
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    info.StartupInfo.wShowWindow = SW_HIDE;
    info.StartupInfo.hStdInput = shared[0];
    info.StartupInfo.hStdOutput = shared[1];
    info.StartupInfo.hStdError = shared[2];
    info.lpAttributeList = attrs.list;
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        exe.parent_path().c_str(), &info.StartupInfo, &child))
        throw std::runtime_error("无法启动媒体组件");
    process.value = child.hProcess;
    thread.value = child.hThread;
    if (!AssignProcessToJobObject(job.value, process.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(process.value, 1);
        throw std::runtime_error("无法启动独立媒体任务");
    }
    output.write.reset();
    error.write.reset();
    ProcessResult result;
    auto deadline = GetTickCount64() + ULONGLONG(timeoutSec) * 1000;
    auto consume = [&](std::string_view chunk) {
        while (!chunk.empty()) {
            const auto end = onLine ? chunk.find_first_of("\r\n") : std::string_view::npos;
            result.out += chunk.substr(0, end);
            if (result.out.size() > limit)
                throw std::runtime_error("媒体数据过大");
            if (end == std::string_view::npos)
                return;
            if (!result.out.empty())
                onLine(result.out);
            result.out.clear();
            chunk.remove_prefix(end + 1);
        }
    };
    bool done = false;
    try {
        for (;;) {
            if (stop.stop_requested())
                throw std::runtime_error("已取消");
            if (GetTickCount64() > deadline)
                throw std::runtime_error("媒体处理超时");
            bool busy = output.drain(consume);
            busy |= error.drain([&](std::string_view chunk) {
                result.err += chunk;
                if (result.err.size() > 65536)
                    result.err.erase(0, result.err.size() - 65536);
            });
            if (done && !busy)
                break;
            done = WaitForSingleObject(process.value, busy ? 0 : 8) == WAIT_OBJECT_0;
        }
    } catch (...) {
        TerminateJobObject(job.value, 1);
        WaitForSingleObject(process.value, 3000);
        throw;
    }
    if (onLine && !result.out.empty()) {
        onLine(result.out);
        result.out.clear();
    }
    DWORD status{};
    if (!GetExitCodeProcess(process.value, &status))
        throw std::runtime_error("媒体任务没有返回结果");
    result.code = int(status);
    return result;
}
} // namespace cf::board
