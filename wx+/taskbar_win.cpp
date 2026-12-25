// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of taskbar.h: the progress shown on the window's taskbar button (Linux: taskbar.cpp, macOS: taskbar_mac.cpp)
#include "taskbar.h"
#include <algorithm>
#include <zen/win.h>
#include <shobjidl.h> //ITaskbarList3

using namespace zen;


class Taskbar::Impl
{
public:
    explicit Impl(HWND hwnd) : hwnd_(hwnd) //throw TaskbarNotAvailable
    {
        //wxWidgets has initialized COM for the main thread. Fails e.g. if explorer.exe is not running (Windows Server Core)
        if (FAILED(::CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&taskbarList_))))
            throw TaskbarNotAvailable();

        if (!hwnd_ || FAILED(taskbarList_->HrInit()))
        {
            taskbarList_->Release();
            throw TaskbarNotAvailable();
        }
    }

    ~Impl()
    {
        taskbarList_->SetProgressState(hwnd_, TBPF_NOPROGRESS);
        taskbarList_->Release();
    }

    //errors don't matter: the button may not exist (yet), e.g. for a hidden window
    void setStatus(Status status)
    {
        const TBPFLAG flag = [&]
        {
            switch (status)
            {
                case Status::normal:        return TBPF_NORMAL;
                case Status::indeterminate: return TBPF_INDETERMINATE;
                case Status::warning:       return TBPF_PAUSED; //yellow
                case Status::error:         return TBPF_ERROR;
                case Status::paused:        return TBPF_PAUSED;
            }
            return TBPF_NORMAL;
        }();
        taskbarList_->SetProgressState(hwnd_, flag);
    }

    void setProgress(double fraction)
    {
        constexpr ULONGLONG total = 100'000;
        taskbarList_->SetProgressValue(hwnd_, static_cast<ULONGLONG>(std::clamp(fraction, 0.0, 1.0) * total), total);
    }

private:
    Impl           (const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    const HWND hwnd_;
    ITaskbarList3* taskbarList_ = nullptr;
};


namespace
{
//only the window that owns the taskbar button can show progress: not a panel, and not a dialog that belongs to the main window
HWND getTaskbarButtonWindow(wxWindow* window)
{
    const wxWindow* topWin = wxGetTopLevelParent(window);
    if (!topWin)
        return nullptr;

    HWND hwnd = static_cast<HWND>(topWin->GetHWND());
    while (const HWND owner = ::GetWindow(hwnd, GW_OWNER))
        hwnd = owner;
    return hwnd;
}
}


Taskbar::Taskbar(wxWindow* window) : pimpl_(std::make_unique<Impl>(getTaskbarButtonWindow(window))) {} //throw TaskbarNotAvailable
Taskbar::~Taskbar() {}

void Taskbar::setStatus(Status status) { pimpl_->setStatus(status); }
void Taskbar::setProgress(double fraction) { pimpl_->setProgress(fraction); }
