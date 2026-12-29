// macOS: disk images as second volumes for the tests of Tests/zen and Tests/sync (attached without admin rights)

#pragma once
#include <zen/build_info.h>
#if defined ZEN_MAC
#include <cstdlib>
#include <string>
#include <zen/file_path.h>
#include <zen/process_exec.h>
#include <zen/sys_error.h>
#include "test.h"

namespace zentest
{
/*  Attaching and detaching can hang (macOS's disk image service: on 2026-12-27 for two hours on the CI Mac), so every hdiutil call
    has a time limit: a call that runs out of it is an error, and further images of this test run fail at once instead of waiting again.
    A failed attach may have attached the image all the same: it is detached, too.
    The scripts are in .github/build: run.sh passes the folder as FFS_TEST_TOOLS                                                         */
class DiskImage
{
public:
    DiskImage(const Zstring& imagePath, const std::string& size, const std::string& fsType, const std::string& volumeName) : //throw SysError
        imagePath_(imagePath)
    {
        using namespace zen;
        try
        {
            hdiutil(60, "create -quiet -size " + utfTo<Zstring>(size) + " -fs " + escapeCommandArg(utfTo<Zstring>(fsType)) +
                    " -volname " + escapeCommandArg(utfTo<Zstring>(volumeName)) + ' ' + escapeCommandArg(imagePath)); //throw SysError
        }
        catch (const SysError&) //"hdiutil create" attaches the image to format it; no destructor call after a failed constructor
        {
            detachByFile();
            throw;
        }
    }

    ~DiskImage()
    {
        using namespace zen;
        if (state_ == State::attached)
            try { detach(true /*force*/); } //throw SysError
            catch (const SysError& e) { reportFailure(__FILE__, __LINE__, "hdiutil detach: " + utfTo<std::string>(e.toString())); }

        if (state_ != State::detached)
            detachByFile();
    }

    void attach(const Zstring& mountPath) //throw SysError
    {
        using namespace zen;
        state_ = State::unknown;
        hdiutil(60, "attach -quiet -nobrowse -noverify -noautoopen -mountpoint " + escapeCommandArg(mountPath) + ' ' + escapeCommandArg(imagePath_)); //throw SysError
        mountPath_ = mountPath;
        state_ = State::attached;
    }

    void detach(bool force) //throw SysError
    {
        using namespace zen;
        hdiutil(30, (force ? "detach -quiet -force " : "detach -quiet ") + escapeCommandArg(mountPath_), true /*evenIfHanging*/); //throw SysError
        state_ = State::detached;
    }

private:
    DiskImage           (const DiskImage&) = delete;
    DiskImage& operator=(const DiskImage&) = delete;

    void detachByFile() const //works without a mounted volume, and is no error if nothing is attached
    {
        using namespace zen;
        try { execute(escapeCommandArg(getToolPath("mac-runner.sh")) + " detach-image " + escapeCommandArg(imagePath_)); } //throw SysError
        catch (const SysError& e) { reportFailure(__FILE__, __LINE__, "disk image still attached? " + utfTo<std::string>(e.toString())); }
    }

    static Zstring getToolPath(const char* name) //throw SysError
    {
        const char* folder = std::getenv("FFS_TEST_TOOLS");
        if (!folder)
            throw zen::SysError(L"FFS_TEST_TOOLS is not set: run the tests with run.sh, or set it to the repository's folder .github/build");
        return zen::appendPath(folder, name);
    }

    static void execute(const Zstring& cmdLine) //throw SysError
    {
        using namespace zen;
        const auto [exitCode, output] = consoleExecute(cmdLine, std::nullopt); //throw SysError, SysErrorTimeOut; the scripts limit the time
        if (exitCode == 124) //time-limit.pl: ran out of time
            hanging_ = true;
        if (exitCode != 0)
            throw SysError(L"exit code " + numberTo<std::wstring>(exitCode) + L": " + utfTo<std::wstring>(cmdLine) + L"\n" + utfTo<std::wstring>(output));
    }

    static void hdiutil(int limitSec, const Zstring& args, bool evenIfHanging = false) //throw SysError
    {
        using namespace zen;
        if (hanging_ && !evenIfHanging)
            throw SysError(L"not tried: an earlier hdiutil call of this test run ran out of time (macOS's disk image service hangs?)");
        execute(escapeCommandArg(getToolPath("time-limit.pl")) + ' ' + numberTo<Zstring>(limitSec) + " hdiutil " + args); //throw SysError
    }

    enum class State { detached, attached, unknown /*attach failed*/ };

    const Zstring imagePath_;
    Zstring mountPath_;
    State state_ = State::detached;
    inline static bool hanging_ = false;
};
}
#endif
