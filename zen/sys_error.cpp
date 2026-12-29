// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "sys_error.h"
#if defined ZEN_LINUX
    #include <gio/gio.h>
#elif defined ZEN_MAC
    #include <cstring> //strerror_r
#endif

using namespace zen;


namespace
{
#if defined ZEN_WIN
std::wstring formatSystemErrorCode(ErrorCode ec)
{
    switch (ec) //the codes file system, process and network code can expect (winerror.h)
    {
            ZEN_CASE_RETURN_STRING(ERROR_SUCCESS);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_FUNCTION);
            ZEN_CASE_RETURN_STRING(ERROR_FILE_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_PATH_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_TOO_MANY_OPEN_FILES);
            ZEN_CASE_RETURN_STRING(ERROR_ACCESS_DENIED);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_HANDLE);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_ENOUGH_MEMORY);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_DRIVE);
            ZEN_CASE_RETURN_STRING(ERROR_CURRENT_DIRECTORY);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_SAME_DEVICE);
            ZEN_CASE_RETURN_STRING(ERROR_NO_MORE_FILES);
            ZEN_CASE_RETURN_STRING(ERROR_WRITE_PROTECT);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_READY);
            ZEN_CASE_RETURN_STRING(ERROR_CRC);
            ZEN_CASE_RETURN_STRING(ERROR_SEEK);
            ZEN_CASE_RETURN_STRING(ERROR_WRITE_FAULT);
            ZEN_CASE_RETURN_STRING(ERROR_READ_FAULT);
            ZEN_CASE_RETURN_STRING(ERROR_GEN_FAILURE);
            ZEN_CASE_RETURN_STRING(ERROR_SHARING_VIOLATION);
            ZEN_CASE_RETURN_STRING(ERROR_LOCK_VIOLATION);
            ZEN_CASE_RETURN_STRING(ERROR_HANDLE_EOF);
            ZEN_CASE_RETURN_STRING(ERROR_HANDLE_DISK_FULL);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_SUPPORTED);
            ZEN_CASE_RETURN_STRING(ERROR_REM_NOT_LIST);
            ZEN_CASE_RETURN_STRING(ERROR_BAD_NETPATH);
            ZEN_CASE_RETURN_STRING(ERROR_NETWORK_BUSY);
            ZEN_CASE_RETURN_STRING(ERROR_DEV_NOT_EXIST);
            ZEN_CASE_RETURN_STRING(ERROR_UNEXP_NET_ERR);
            ZEN_CASE_RETURN_STRING(ERROR_NETNAME_DELETED);
            ZEN_CASE_RETURN_STRING(ERROR_NETWORK_ACCESS_DENIED);
            ZEN_CASE_RETURN_STRING(ERROR_BAD_NET_NAME);
            ZEN_CASE_RETURN_STRING(ERROR_FILE_EXISTS);
            ZEN_CASE_RETURN_STRING(ERROR_CANNOT_MAKE);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_PARAMETER);
            ZEN_CASE_RETURN_STRING(ERROR_BROKEN_PIPE);
            ZEN_CASE_RETURN_STRING(ERROR_OPEN_FAILED);
            ZEN_CASE_RETURN_STRING(ERROR_BUFFER_OVERFLOW);
            ZEN_CASE_RETURN_STRING(ERROR_DISK_FULL);
            ZEN_CASE_RETURN_STRING(ERROR_CALL_NOT_IMPLEMENTED);
            ZEN_CASE_RETURN_STRING(ERROR_SEM_TIMEOUT);
            ZEN_CASE_RETURN_STRING(ERROR_INSUFFICIENT_BUFFER);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_NAME);
            ZEN_CASE_RETURN_STRING(ERROR_MOD_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_PROC_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_DIR_NOT_EMPTY);
            ZEN_CASE_RETURN_STRING(ERROR_BAD_PATHNAME);
            ZEN_CASE_RETURN_STRING(ERROR_BUSY);
            ZEN_CASE_RETURN_STRING(ERROR_ALREADY_EXISTS);
            ZEN_CASE_RETURN_STRING(ERROR_FILENAME_EXCED_RANGE);
            ZEN_CASE_RETURN_STRING(ERROR_ENVVAR_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_MORE_DATA);
            ZEN_CASE_RETURN_STRING(ERROR_NO_MORE_ITEMS);
            ZEN_CASE_RETURN_STRING(ERROR_DIRECTORY);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_OWNER);
            ZEN_CASE_RETURN_STRING(ERROR_PARTIAL_COPY);
            ZEN_CASE_RETURN_STRING(ERROR_OPERATION_ABORTED);
            ZEN_CASE_RETURN_STRING(ERROR_IO_PENDING);
            ZEN_CASE_RETURN_STRING(ERROR_NOACCESS);
            ZEN_CASE_RETURN_STRING(ERROR_CANTOPEN);
            ZEN_CASE_RETURN_STRING(ERROR_CANTREAD);
            ZEN_CASE_RETURN_STRING(ERROR_CANTWRITE);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_FLAGS);
            ZEN_CASE_RETURN_STRING(ERROR_UNRECOGNIZED_VOLUME);
            ZEN_CASE_RETURN_STRING(ERROR_FILE_INVALID);
            ZEN_CASE_RETURN_STRING(ERROR_NO_TOKEN);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_A_REPARSE_POINT);
            ZEN_CASE_RETURN_STRING(ERROR_REPARSE_TAG_INVALID);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_REPARSE_DATA);
            ZEN_CASE_RETURN_STRING(ERROR_CANT_RESOLVE_FILENAME);
            ZEN_CASE_RETURN_STRING(ERROR_PRIVILEGE_NOT_HELD);
            ZEN_CASE_RETURN_STRING(ERROR_LOGON_FAILURE);
            ZEN_CASE_RETURN_STRING(ERROR_NO_UNICODE_TRANSLATION);
            ZEN_CASE_RETURN_STRING(ERROR_TIMEOUT);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_DATA);
            ZEN_CASE_RETURN_STRING(ERROR_ELEVATION_REQUIRED);
            ZEN_CASE_RETURN_STRING(ERROR_DISK_QUOTA_EXCEEDED);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(ERROR_CANCELLED);
            ZEN_CASE_RETURN_STRING(ERROR_CONNECTION_REFUSED);
            ZEN_CASE_RETURN_STRING(ERROR_CONNECTION_ABORTED);
            ZEN_CASE_RETURN_STRING(ERROR_NETWORK_UNREACHABLE);
            ZEN_CASE_RETURN_STRING(ERROR_HOST_UNREACHABLE);
            ZEN_CASE_RETURN_STRING(ERROR_RETRY);
            ZEN_CASE_RETURN_STRING(ERROR_USER_MAPPED_FILE);
            ZEN_CASE_RETURN_STRING(ERROR_FILE_READ_ONLY);
            ZEN_CASE_RETURN_STRING(ERROR_FILE_CORRUPT);
            ZEN_CASE_RETURN_STRING(ERROR_DISK_CORRUPT);
            ZEN_CASE_RETURN_STRING(ERROR_DEVICE_NOT_CONNECTED);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_A_CLOUD_FILE);
            ZEN_CASE_RETURN_STRING(ERROR_CLOUD_FILE_PROVIDER_NOT_RUNNING);
            ZEN_CASE_RETURN_STRING(ERROR_STOPPED_ON_SYMLINK);
            ZEN_CASE_RETURN_STRING(ERROR_SYMLINK_NOT_SUPPORTED);
            ZEN_CASE_RETURN_STRING(ERROR_CANT_ACCESS_FILE);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_USER_BUFFER);
            ZEN_CASE_RETURN_STRING(ERROR_WORKING_SET_QUOTA);
            ZEN_CASE_RETURN_STRING(ERROR_NO_SYSTEM_RESOURCES);
            ZEN_CASE_RETURN_STRING(ERROR_NOTIFY_ENUM_DIR);
            ZEN_CASE_RETURN_STRING(ERROR_NO_SUCH_PRIVILEGE);
            ZEN_CASE_RETURN_STRING(ERROR_NO_SUCH_DEVICE);
            ZEN_CASE_RETURN_STRING(ERROR_DEVICE_REMOVED);
            ZEN_CASE_RETURN_STRING(ERROR_MEDIA_CHANGED);
            //Winsock (winerror.h has them, too)
            ZEN_CASE_RETURN_STRING(WSAEINTR);
            ZEN_CASE_RETURN_STRING(WSAEACCES);
            ZEN_CASE_RETURN_STRING(WSAEFAULT);
            ZEN_CASE_RETURN_STRING(WSAEINVAL);
            ZEN_CASE_RETURN_STRING(WSAEMFILE);
            ZEN_CASE_RETURN_STRING(WSAEWOULDBLOCK);
            ZEN_CASE_RETURN_STRING(WSAEINPROGRESS);
            ZEN_CASE_RETURN_STRING(WSAEALREADY);
            ZEN_CASE_RETURN_STRING(WSAENOTSOCK);
            ZEN_CASE_RETURN_STRING(WSAEDESTADDRREQ);
            ZEN_CASE_RETURN_STRING(WSAEMSGSIZE);
            ZEN_CASE_RETURN_STRING(WSAEPROTOTYPE);
            ZEN_CASE_RETURN_STRING(WSAENOPROTOOPT);
            ZEN_CASE_RETURN_STRING(WSAEPROTONOSUPPORT);
            ZEN_CASE_RETURN_STRING(WSAESOCKTNOSUPPORT);
            ZEN_CASE_RETURN_STRING(WSAEOPNOTSUPP);
            ZEN_CASE_RETURN_STRING(WSAEPFNOSUPPORT);
            ZEN_CASE_RETURN_STRING(WSAEAFNOSUPPORT);
            ZEN_CASE_RETURN_STRING(WSAEADDRINUSE);
            ZEN_CASE_RETURN_STRING(WSAEADDRNOTAVAIL);
            ZEN_CASE_RETURN_STRING(WSAENETDOWN);
            ZEN_CASE_RETURN_STRING(WSAENETUNREACH);
            ZEN_CASE_RETURN_STRING(WSAENETRESET);
            ZEN_CASE_RETURN_STRING(WSAECONNABORTED);
            ZEN_CASE_RETURN_STRING(WSAECONNRESET);
            ZEN_CASE_RETURN_STRING(WSAENOBUFS);
            ZEN_CASE_RETURN_STRING(WSAEISCONN);
            ZEN_CASE_RETURN_STRING(WSAENOTCONN);
            ZEN_CASE_RETURN_STRING(WSAESHUTDOWN);
            ZEN_CASE_RETURN_STRING(WSAETIMEDOUT);
            ZEN_CASE_RETURN_STRING(WSAECONNREFUSED);
            ZEN_CASE_RETURN_STRING(WSAEHOSTDOWN);
            ZEN_CASE_RETURN_STRING(WSAEHOSTUNREACH);
            ZEN_CASE_RETURN_STRING(WSAEPROCLIM);
            ZEN_CASE_RETURN_STRING(WSASYSNOTREADY);
            ZEN_CASE_RETURN_STRING(WSAVERNOTSUPPORTED);
            ZEN_CASE_RETURN_STRING(WSANOTINITIALISED);
            ZEN_CASE_RETURN_STRING(WSATYPE_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(WSAHOST_NOT_FOUND);
            ZEN_CASE_RETURN_STRING(WSATRY_AGAIN);
            ZEN_CASE_RETURN_STRING(WSANO_RECOVERY);
            ZEN_CASE_RETURN_STRING(WSANO_DATA);
            ZEN_CASE_RETURN_STRING(ERROR_INVALID_SECURITY_DESCR);
            ZEN_CASE_RETURN_STRING(ERROR_NO_SECURITY_ON_OBJECT);
            ZEN_CASE_RETURN_STRING(ERROR_BAD_DEVICE);
            ZEN_CASE_RETURN_STRING(ERROR_BAD_UNIT);
            ZEN_CASE_RETURN_STRING(ERROR_NO_MEDIA_IN_DRIVE);
            ZEN_CASE_RETURN_STRING(ERROR_NOT_ALL_ASSIGNED);
        default:
            return replaceCpy(_("Error code %x"), L"%x", numberTo<std::wstring>(ec));
    }
}
#else
std::wstring formatSystemErrorCode(ErrorCode ec)
{
    switch (ec) //pretty much all codes currently used on CentOS 7 and macOS 10.15
    {
            ZEN_CASE_RETURN_STRING(EPERM);
            ZEN_CASE_RETURN_STRING(ENOENT);
            ZEN_CASE_RETURN_STRING(ESRCH);
            ZEN_CASE_RETURN_STRING(EINTR);
            ZEN_CASE_RETURN_STRING(EIO);
            ZEN_CASE_RETURN_STRING(ENXIO);
            ZEN_CASE_RETURN_STRING(E2BIG);
            ZEN_CASE_RETURN_STRING(ENOEXEC);
            ZEN_CASE_RETURN_STRING(EBADF);
            ZEN_CASE_RETURN_STRING(ECHILD);
            ZEN_CASE_RETURN_STRING(EAGAIN);
            ZEN_CASE_RETURN_STRING(ENOMEM);
            ZEN_CASE_RETURN_STRING(EACCES);
            ZEN_CASE_RETURN_STRING(EFAULT);
            ZEN_CASE_RETURN_STRING(ENOTBLK);
            ZEN_CASE_RETURN_STRING(EBUSY);
            ZEN_CASE_RETURN_STRING(EEXIST);
            ZEN_CASE_RETURN_STRING(EXDEV);
            ZEN_CASE_RETURN_STRING(ENODEV);
            ZEN_CASE_RETURN_STRING(ENOTDIR);
            ZEN_CASE_RETURN_STRING(EISDIR);
            ZEN_CASE_RETURN_STRING(EINVAL);
            ZEN_CASE_RETURN_STRING(ENFILE);
            ZEN_CASE_RETURN_STRING(EMFILE);
            ZEN_CASE_RETURN_STRING(ENOTTY);
            ZEN_CASE_RETURN_STRING(ETXTBSY);
            ZEN_CASE_RETURN_STRING(EFBIG);
            ZEN_CASE_RETURN_STRING(ENOSPC);
            ZEN_CASE_RETURN_STRING(ESPIPE);
            ZEN_CASE_RETURN_STRING(EROFS);
            ZEN_CASE_RETURN_STRING(EMLINK);
            ZEN_CASE_RETURN_STRING(EPIPE);
            ZEN_CASE_RETURN_STRING(EDOM);
            ZEN_CASE_RETURN_STRING(ERANGE);
            ZEN_CASE_RETURN_STRING(EDEADLK);
            ZEN_CASE_RETURN_STRING(ENAMETOOLONG);
            ZEN_CASE_RETURN_STRING(ENOLCK);
            ZEN_CASE_RETURN_STRING(ENOSYS);
            ZEN_CASE_RETURN_STRING(ENOTEMPTY);
            ZEN_CASE_RETURN_STRING(ELOOP);
            ZEN_CASE_RETURN_STRING(ENOMSG);
            ZEN_CASE_RETURN_STRING(EIDRM);
            ZEN_CASE_RETURN_STRING(ENOSTR);
            ZEN_CASE_RETURN_STRING(ENODATA);
            ZEN_CASE_RETURN_STRING(ETIME);
            ZEN_CASE_RETURN_STRING(ENOSR);
            ZEN_CASE_RETURN_STRING(EREMOTE);
            ZEN_CASE_RETURN_STRING(ENOLINK);
            ZEN_CASE_RETURN_STRING(EPROTO);
            ZEN_CASE_RETURN_STRING(EMULTIHOP);
            ZEN_CASE_RETURN_STRING(EBADMSG);
            ZEN_CASE_RETURN_STRING(EOVERFLOW);
            ZEN_CASE_RETURN_STRING(EILSEQ);
            ZEN_CASE_RETURN_STRING(EUSERS);
            ZEN_CASE_RETURN_STRING(ENOTSOCK);
            ZEN_CASE_RETURN_STRING(EDESTADDRREQ);
            ZEN_CASE_RETURN_STRING(EMSGSIZE);
            ZEN_CASE_RETURN_STRING(EPROTOTYPE);
            ZEN_CASE_RETURN_STRING(ENOPROTOOPT);
            ZEN_CASE_RETURN_STRING(EPROTONOSUPPORT);
            ZEN_CASE_RETURN_STRING(ESOCKTNOSUPPORT);
            ZEN_CASE_RETURN_STRING(ENOTSUP);
            ZEN_CASE_RETURN_STRING(EPFNOSUPPORT);
            ZEN_CASE_RETURN_STRING(EAFNOSUPPORT);
            ZEN_CASE_RETURN_STRING(EADDRINUSE);
            ZEN_CASE_RETURN_STRING(EADDRNOTAVAIL);
            ZEN_CASE_RETURN_STRING(ENETDOWN);
            ZEN_CASE_RETURN_STRING(ENETUNREACH);
            ZEN_CASE_RETURN_STRING(ENETRESET);
            ZEN_CASE_RETURN_STRING(ECONNABORTED);
            ZEN_CASE_RETURN_STRING(ECONNRESET);
            ZEN_CASE_RETURN_STRING(ENOBUFS);
            ZEN_CASE_RETURN_STRING(EISCONN);
            ZEN_CASE_RETURN_STRING(ENOTCONN);
            ZEN_CASE_RETURN_STRING(ESHUTDOWN);
            ZEN_CASE_RETURN_STRING(ETOOMANYREFS);
            ZEN_CASE_RETURN_STRING(ETIMEDOUT);
            ZEN_CASE_RETURN_STRING(ECONNREFUSED);
            ZEN_CASE_RETURN_STRING(EHOSTDOWN);
            ZEN_CASE_RETURN_STRING(EHOSTUNREACH);
            ZEN_CASE_RETURN_STRING(EALREADY);
            ZEN_CASE_RETURN_STRING(EINPROGRESS);
            ZEN_CASE_RETURN_STRING(ESTALE);
            ZEN_CASE_RETURN_STRING(EDQUOT);
            ZEN_CASE_RETURN_STRING(ECANCELED);
            ZEN_CASE_RETURN_STRING(EOWNERDEAD);
            ZEN_CASE_RETURN_STRING(ENOTRECOVERABLE);

#if defined ZEN_LINUX
            ZEN_CASE_RETURN_STRING(ECHRNG);
            ZEN_CASE_RETURN_STRING(EL2NSYNC);
            ZEN_CASE_RETURN_STRING(EL3HLT);
            ZEN_CASE_RETURN_STRING(EL3RST);
            ZEN_CASE_RETURN_STRING(ELNRNG);
            ZEN_CASE_RETURN_STRING(EUNATCH);
            ZEN_CASE_RETURN_STRING(ENOCSI);
            ZEN_CASE_RETURN_STRING(EL2HLT);
            ZEN_CASE_RETURN_STRING(EBADE);
            ZEN_CASE_RETURN_STRING(EBADR);
            ZEN_CASE_RETURN_STRING(EXFULL);
            ZEN_CASE_RETURN_STRING(ENOANO);
            ZEN_CASE_RETURN_STRING(EBADRQC);
            ZEN_CASE_RETURN_STRING(EBADSLT);
            ZEN_CASE_RETURN_STRING(EBFONT);
            ZEN_CASE_RETURN_STRING(ENONET);
            ZEN_CASE_RETURN_STRING(ENOPKG);
            ZEN_CASE_RETURN_STRING(EADV);
            ZEN_CASE_RETURN_STRING(ESRMNT);
            ZEN_CASE_RETURN_STRING(ECOMM);
            ZEN_CASE_RETURN_STRING(EDOTDOT);
            ZEN_CASE_RETURN_STRING(ENOTUNIQ);
            ZEN_CASE_RETURN_STRING(EBADFD);
            ZEN_CASE_RETURN_STRING(EREMCHG);
            ZEN_CASE_RETURN_STRING(ELIBACC);
            ZEN_CASE_RETURN_STRING(ELIBBAD);
            ZEN_CASE_RETURN_STRING(ELIBSCN);
            ZEN_CASE_RETURN_STRING(ELIBMAX);
            ZEN_CASE_RETURN_STRING(ELIBEXEC);
            ZEN_CASE_RETURN_STRING(ERESTART);
            ZEN_CASE_RETURN_STRING(ESTRPIPE);
            ZEN_CASE_RETURN_STRING(EUCLEAN);
            ZEN_CASE_RETURN_STRING(ENOTNAM);
            ZEN_CASE_RETURN_STRING(ENAVAIL);
            ZEN_CASE_RETURN_STRING(EISNAM);
            ZEN_CASE_RETURN_STRING(EREMOTEIO);
            ZEN_CASE_RETURN_STRING(ENOMEDIUM);
            ZEN_CASE_RETURN_STRING(EMEDIUMTYPE);
            ZEN_CASE_RETURN_STRING(ENOKEY);
            ZEN_CASE_RETURN_STRING(EKEYEXPIRED);
            ZEN_CASE_RETURN_STRING(EKEYREVOKED);
            ZEN_CASE_RETURN_STRING(EKEYREJECTED);
            ZEN_CASE_RETURN_STRING(ERFKILL);
            ZEN_CASE_RETURN_STRING(EHWPOISON);
#elif defined ZEN_MAC //BSD/Darwin-specific codes (ENOTSUP and EOPNOTSUPP differ on macOS, but are the same value on Linux)
            ZEN_CASE_RETURN_STRING(EOPNOTSUPP);
            ZEN_CASE_RETURN_STRING(EPROCLIM);
            ZEN_CASE_RETURN_STRING(EBADRPC);
            ZEN_CASE_RETURN_STRING(ERPCMISMATCH);
            ZEN_CASE_RETURN_STRING(EPROGUNAVAIL);
            ZEN_CASE_RETURN_STRING(EPROGMISMATCH);
            ZEN_CASE_RETURN_STRING(EPROCUNAVAIL);
            ZEN_CASE_RETURN_STRING(EFTYPE);
            ZEN_CASE_RETURN_STRING(EAUTH);
            ZEN_CASE_RETURN_STRING(ENEEDAUTH);
            ZEN_CASE_RETURN_STRING(EPWROFF);
            ZEN_CASE_RETURN_STRING(EDEVERR);
            ZEN_CASE_RETURN_STRING(EBADEXEC);
            ZEN_CASE_RETURN_STRING(EBADARCH);
            ZEN_CASE_RETURN_STRING(ESHLIBVERS);
            ZEN_CASE_RETURN_STRING(EBADMACHO);
            ZEN_CASE_RETURN_STRING(ENOATTR);
            ZEN_CASE_RETURN_STRING(ENOPOLICY);
            ZEN_CASE_RETURN_STRING(EQFULL);
#endif
        default:
            return replaceCpy(_("Error code %x"), L"%x", numberTo<std::wstring>(ec));
    }
}
#endif
}


#if defined ZEN_LINUX
std::wstring zen::formatGlibError(const std::string& functionName, GError* error)
{
    if (!error)
        return formatSystemError(functionName, L"", _("Error description not available.") + L" null GError");

    if (error->domain == G_FILE_ERROR) //"values corresponding to errno codes"
        return formatSystemError(functionName, error->code);

    std::wstring errorCode;
    if (error->domain == G_IO_ERROR)
        errorCode = [&] -> std::wstring
    {
        switch (error->code) //GIOErrorEnum: https://gitlab.gnome.org/GNOME/glib/-/blob/master/gio/gioenums.h#L530
        {
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_FAILED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_FOUND);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_EXISTS);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_IS_DIRECTORY);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_DIRECTORY);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_EMPTY);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_REGULAR_FILE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_SYMBOLIC_LINK);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_MOUNTABLE_FILE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_FILENAME_TOO_LONG);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_INVALID_FILENAME);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_TOO_MANY_LINKS);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NO_SPACE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_INVALID_ARGUMENT);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PERMISSION_DENIED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_SUPPORTED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_MOUNTED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_ALREADY_MOUNTED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_CLOSED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_CANCELLED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PENDING);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_READ_ONLY);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_CANT_CREATE_BACKUP);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_WRONG_ETAG);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_TIMED_OUT);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_WOULD_RECURSE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_BUSY);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_WOULD_BLOCK);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_HOST_NOT_FOUND);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_WOULD_MERGE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_FAILED_HANDLED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_TOO_MANY_OPEN_FILES);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_INITIALIZED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_ADDRESS_IN_USE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PARTIAL_INPUT);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_INVALID_DATA);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_DBUS_ERROR);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_HOST_UNREACHABLE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NETWORK_UNREACHABLE);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_CONNECTION_REFUSED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PROXY_FAILED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PROXY_AUTH_FAILED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PROXY_NEED_AUTH);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_PROXY_NOT_ALLOWED);
#ifndef GLIB_CHECK_VERSION //e.g Debian 8 (GLib 2.42)     CentOS 7 (GLib 2.56)
#error Where is GLib?
#endif
#if GLIB_CHECK_VERSION(2, 44, 0)
                static_assert(G_IO_ERROR_BROKEN_PIPE == G_IO_ERROR_CONNECTION_CLOSED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_CONNECTION_CLOSED);
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_NOT_CONNECTED);
#endif
#if GLIB_CHECK_VERSION(2, 48, 0)
                ZEN_CASE_RETURN_STRING(G_IO_ERROR_MESSAGE_TOO_LARGE);
#endif
            default:
                return replaceCpy<std::wstring>(L"GIO error %x", L"%x", numberTo<std::wstring>(error->code));
        }
    }();
    else
    {
        //g-file-error-quark => g-file-error
        //g-io-error-quark   => g-io-error
        std::wstring domain = utfTo<std::wstring>(::g_quark_to_string(error->domain)); //e.g. "g-io-error-quark"
        if (endsWith(domain, L"-quark"))
            domain = beforeLast(domain, L"-", IfNotFoundReturn::none);

        errorCode = domain + L' ' + numberTo<std::wstring>(error->code); //e.g. "g-io-error 15"
    }

    const std::wstring errorMsg = utfTo<std::wstring>(error->message); //e.g. "Unable to find or create trash directory for file.txt"

    return formatSystemError(functionName, errorCode, errorMsg);
}
#endif



std::wstring zen::getSystemErrorDescription(ErrorCode ec) //return empty string on error
{
    const ErrorCode ecCurrent = getLastError(); //not necessarily == ec
#if defined ZEN_WIN
    ZEN_ON_SCOPE_EXIT(::SetLastError(ecCurrent));

    //FORMAT_MESSAGE_IGNORE_INSERTS: messages with %1 placeholders must not read arguments that are not there
    LPWSTR buf = nullptr;
    if (::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                         nullptr, ec, 0 /*dwLanguageId: the user's language, falling back to English*/, reinterpret_cast<LPWSTR>(&buf), 0, nullptr) == 0 || !buf)
        return std::wstring();
    ZEN_ON_SCOPE_EXIT(::LocalFree(buf));
    std::wstring errorMsg = buf;
#else
    ZEN_ON_SCOPE_EXIT(errno = ecCurrent);

#if defined ZEN_LINUX
    std::wstring errorMsg = utfTo<std::wstring>(::g_strerror(ec)); //... vs strerror(): "marginally improves thread safety, and marginally improves consistency"
#elif defined ZEN_MAC
    char buf[1024] = {}; //POSIX strerror_r(): thread-safe; on error (e.g. unknown code) the buffer still holds "Unknown error: <ec>"
    (void)::strerror_r(ec, buf, sizeof(buf));
    std::wstring errorMsg = utfTo<std::wstring>(buf);
#elif !defined ZEN_WIN
    #error "not implemented for this platform"
#endif
#endif

    trim(errorMsg); //Windows messages seem to end with a space...
    return errorMsg;
}


std::wstring zen::formatSystemError(const std::string& functionName, ErrorCode ec)
{
    return formatSystemError(functionName, formatSystemErrorCode(ec), getSystemErrorDescription(ec));
}


std::wstring zen::formatSystemError(const std::string& functionName, const std::wstring& errorCode, const std::wstring& errorMsg)
{
    std::wstring output = trimCpy(errorCode);

    const std::wstring errorMsgFmt = trimCpy(errorMsg);
    if (!output.empty() && !errorMsgFmt.empty())
        output += L": ";

    output += errorMsgFmt;

    if (!functionName.empty())
        output += L" [" + utfTo<std::wstring>(functionName) + L']';

    return trimCpy(output);
}


#if defined ZEN_WIN
std::wstring zen::formatHResult(const std::string& functionName, HRESULT hr)
{
    std::wstring errorCode = L"0x" + printNumber<std::wstring>(L"%08x", static_cast<unsigned int>(hr));
    std::wstring errorMsg;
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32) //e.g. 0x80070005 = E_ACCESSDENIED = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)
    {
        const DWORD ec = HRESULT_CODE(hr);
        errorCode += L" (" + formatSystemErrorCode(ec) + L')';
        errorMsg = getSystemErrorDescription(ec);
    }
    else
    {
        LPWSTR buf = nullptr; //the system knows COM's common HRESULTs (E_FAIL, E_NOINTERFACE, ...)
        if (::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                             nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr) != 0 && buf)
        {
            errorMsg = buf;
            ::LocalFree(buf);
        }
    }
    return formatSystemError(functionName, errorCode, errorMsg);
}
#endif
