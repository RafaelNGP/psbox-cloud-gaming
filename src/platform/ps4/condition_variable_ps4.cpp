// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Portions derived from LLVM libc++ condition_variable.cpp
// Adjusted for PS4 / OpenOrbis ABI where FreeBSD kernel returns ETIMEDOUT=60
// while toolchain libc++ was compiled expecting Linux ETIMEDOUT=110.

#ifdef __ORBIS__

#include <__config>

#ifndef _LIBCPP_HAS_NO_THREADS

#include <condition_variable>
#include <thread>
#include <system_error>
#include <cerrno>

_LIBCPP_BEGIN_NAMESPACE_STD

void
condition_variable::notify_one() _NOEXCEPT
{
    __libcpp_condvar_signal(&__cv_);
}

void
condition_variable::notify_all() _NOEXCEPT
{
    __libcpp_condvar_broadcast(&__cv_);
}

void
condition_variable::wait(unique_lock<mutex>& lk) _NOEXCEPT
{
    if (!lk.owns_lock())
        return;
    int ec = 0;
    do {
        ec = __libcpp_condvar_wait(&__cv_, lk.mutex()->native_handle());
    } while (ec == EINTR || ec == 4);
}

void
condition_variable::__do_timed_wait(unique_lock<mutex>& lk,
     chrono::time_point<chrono::system_clock, chrono::nanoseconds> tp) _NOEXCEPT
{
    using namespace chrono;
    if (!lk.owns_lock())
        return;
    nanoseconds d = tp.time_since_epoch();
    if (d > nanoseconds(0x59682F000000E941))
        d = nanoseconds(0x59682F000000E941);
    __libcpp_timespec_t ts;
    seconds s = duration_cast<seconds>(d);
    typedef decltype(ts.tv_sec) ts_sec;
    _LIBCPP_CONSTEXPR ts_sec ts_sec_max = numeric_limits<ts_sec>::max();
    if (s.count() < ts_sec_max)
    {
        ts.tv_sec = static_cast<ts_sec>(s.count());
        ts.tv_nsec = static_cast<decltype(ts.tv_nsec)>((d - s).count());
    }
    else
    {
        ts.tv_sec = ts_sec_max;
        ts.tv_nsec = giga::num - 1;
    }
    int ec = 0;
    do {
        ec = __libcpp_condvar_timedwait(&__cv_, lk.mutex()->native_handle(), &ts);
    } while (ec == EINTR || ec == 4);
    // Never throw from _NOEXCEPT __do_timed_wait (calling __throw_system_error here invokes std::terminate).
    (void)ec;
}

void
notify_all_at_thread_exit(condition_variable& cond, unique_lock<mutex> lk)
{
    auto& tl_ptr = __thread_local_data();
    if (tl_ptr.get() == nullptr) {
        tl_ptr.set_pointer(new __thread_struct);
    }
    __thread_local_data()->notify_all_at_thread_exit(&cond, lk.release());
}

_LIBCPP_END_NAMESPACE_STD

#endif // !_LIBCPP_HAS_NO_THREADS
#endif // __ORBIS__
