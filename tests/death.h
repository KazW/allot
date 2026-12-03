#pragma once

// Runs code that is expected to abort, in a forked child, and reports how it
// ended and what it wrote to stderr. The assertion tests use it: a violated
// ALLOT_EXPECT aborts the process, so it can't be checked in-process.

#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <cstdlib>
#include <string>

// An expected abort must leave no core. With a piped core_pattern (systemd-coredump) the kernel
// ignores RLIMIT_CORE (core(5)), so only making the process non-dumpable stops the dump.
inline void forbidCore() {
    const rlimit noCore{0, 0};
    setrlimit(RLIMIT_CORE, &noCore);
    prctl(PR_SET_DUMPABLE, 0);
}

struct Death {
    bool aborted = false;      // the child ended on SIGABRT
    bool exitedClean = false;  // the child returned normally
    std::string err;           // what the child wrote to stderr
};

template <typename Fn>  // test helper, outside the core: the callable is a template parameter
Death runForDeath(const Fn &fn) {
    Death death;
    std::array<int, 2> fds{};
    if (pipe(fds.data()) != 0)
        return death;
    const pid_t pid = fork();
    if (pid == 0) {
        forbidCore();
        dup2(fds.at(1), STDERR_FILENO);
        close(fds.at(0));
        close(fds.at(1));
        fn();
        _exit(0);
    }
    close(fds.at(1));
    if (pid < 0) {  // no child ran: report failure, and wait for nothing
        close(fds.at(0));
        return death;
    }
    std::array<char, 512> buffer{};
    for (ssize_t n = read(fds.at(0), buffer.data(), buffer.size()); n > 0;
         n = read(fds.at(0), buffer.data(), buffer.size()))
        death.err.append(buffer.data(), static_cast<size_t>(n));
    close(fds.at(0));
    int status = 0;
    waitpid(pid, &status, 0);
    death.aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    death.exitedClean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    return death;
}
