/* corefx System.Native feature macros for the PS Vita.
 *
 * corefx normally generates this from Common/pal_config.h.in with its own CMake
 * feature tests. Those probe the *host*, so they cannot run for a cross target
 * with no machine to ask -- which is why Mono's configure leaves the whole
 * subsystem unbuilt (MONO_NATIVE_CC empty) and mono/native/Makefile then fails
 * with a confusing libtool error.
 *
 * Written by hand instead. Every macro here is #cmakedefine01 upstream, meaning
 * it is always defined to 0 or 1 and tested with #if, so none may be omitted.
 *
 * Defaulting to 0 is deliberate and safe: each of these guards a platform fast
 * path that has a portable fallback beside it (HAVE_LSEEK64 -> lseek,
 * HAVE_READDIR_R -> readdir, and so on). Turning one on without the newlib
 * support behind it would break the build or, worse, silently misbehave. Turn
 * one on only with evidence.
 *
 * Why this is needed at all: Mono 6.12's BCL routes File.Exists through
 * Interop.Sys, so nothing runs without System.Native. See docs/mono-port.md. */

#pragma once

/* Identifies the platform in corefx's own diagnostics. */
#define PAL_UNIX_NAME "VITA"

#define HAVE_LSEEK64 0
#define HAVE_MMAP64 0
#define HAVE_FTRUNCATE64 0
#define HAVE_POSIX_FADVISE64 0
#define HAVE_FLOCK64 0
#define HAVE_F_DUPFD_CLOEXEC 0
#define HAVE_O_CLOEXEC 0
#define HAVE_GETIFADDRS 0
#define HAVE_UTSNAME_DOMAINNAME 0
#define HAVE_STAT64 0
#define HAVE_PIPE2 0
#define HAVE_STAT_BIRTHTIME 0
#define HAVE_STAT_TIMESPEC 0
#define HAVE_STAT_TIM 0
#define HAVE_STAT_NSEC 0
#define HAVE_STAT_FLAGS 0
#define HAVE_LCHFLAGS 0
#define HAVE_GNU_STRERROR_R 0
#define HAVE_READDIR_R 0
#define HAVE_DIRENT_NAME_LEN 0
#define HAVE_MNTINFO 0
#define HAVE_STATFS_FSTYPENAME 0
#define HAVE_STATVFS_FSTYPENAME 0
#define HAVE_STRCPY_S 0
#define HAVE_STRLCPY 0
#define HAVE_SHM_OPEN_THAT_WORKS_WELL_ENOUGH_WITH_MMAP 0
#define HAVE_POSIX_ADVISE 0
#define PRIORITY_REQUIRES_INT_WHO 0
#define KEVENT_REQUIRES_INT_PARAMS 0
#define HAVE_IOCTL 0
#define HAVE_TIOCGWINSZ 0
#define HAVE_SCHED_GETAFFINITY 0
#define HAVE_SCHED_SETAFFINITY 0
#define HAVE_ARC4RANDOM_BUF 0
#define KEVENT_HAS_VOID_UDATA 0
#define HAVE_FDS_BITS 0
#define HAVE_PRIVATE_FDS_BITS 0
#define HAVE_STATFS 0
#define HAVE_SYS_SOCKIO_H 0
#define HAVE_SYS_POLL_H 0
#define HAVE_EPOLL 0
#define HAVE_ACCEPT4 0
#define HAVE_KQUEUE 0
#define HAVE_SENDFILE_4 0
#define HAVE_SENDFILE_6 0
#define HAVE_FCOPYFILE 0
#define HAVE_GETNAMEINFO_SIGNED_FLAGS 0
#define HAVE_GETPEEREID 0
#define HAVE_SUPPORT_FOR_DUAL_MODE_IPV4_PACKET_INFO 0
#define HAVE_TCGETATTR 0
#define HAVE_TCSETATTR 0
#define HAVE_ECHO 0
#define HAVE_ICANON 0
#define HAVE_TCSANOW 0
#define HAVE_IN_PKTINFO 0
#define HAVE_IP_MREQN 0
#define HAVE_TCP_VAR_H 0
#define HAVE_RT_MSGHDR 0
#define HAVE_SYS_SYSCTL_H 0
#define HAVE_LINUX_RTNETLINK_H 0
#define HAVE_GETDOMAINNAME_SIZET 0
#define HAVE_INOTIFY 0
#define HAVE_CLOCK_MONOTONIC 0
#define HAVE_CLOCK_REALTIME 0
#define HAVE_MACH_ABSOLUTE_TIME 0
#define HAVE_MACH_TIMEBASE_INFO 0
#define HAVE_CURLM_ADDED_ALREADY 0
#define HAVE_CURL_HTTP_VERSION_2TLS 0
#define HAVE_CURLPIPE_MULTIPLEX 0
#define HAVE_CURL_SSLVERSION_TLS 0
#define HAVE_TCP_H_TCPSTATE_ENUM 0
#define HAVE_TCP_FSM_H 0
#define HAVE_GSSFW_HEADERS 0
#define HAVE_GSS_SPNEGO_MECHANISM 0
#define HAVE_GSS_KRB5_CRED_NO_CI_FLAGS_X 0
#define HAVE_HEIMDAL_HEADERS 0
#define HAVE_NSGETENVIRON 0
#define HAVE_CRT_EXTERNS_H 0
#define HAVE_GETDOMAINNAME 0
#define HAVE_UNAME 0
#define HAVE_FUTIMES 0
#define HAVE_FUTIMENS 0
#define HAVE_MKSTEMPS 1
/* newlib declares both in <stdlib.h>. */
#define HAVE_MKSTEMP 1
#define IPV6MR_INTERFACE_UNSIGNED 0
#define BIND_ADDRLEN_UNSIGNED 0
#define INOTIFY_RM_WATCH_WD_UNSIGNED 0
#define HAVE_IN_EXCL_UNLINK 0
