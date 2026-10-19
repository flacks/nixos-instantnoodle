#include "target.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#include <string>

int main() {
    // A core that accepts but never completes the PipeWire handshake must not
    // leave the camera startup thread waiting indefinitely.
    char directory[] = "/tmp/camera-target-XXXXXX";
    assert(mkdtemp(directory));
    const std::string path = std::string(directory) + "/silent-core";
    int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); assert(server >= 0);
    sockaddr_un address{}; address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.c_str(), path.size()+1);
    assert(bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    assert(listen(server,1) == 0);
    const pid_t child = fork(); assert(child >= 0);
    if (!child) { const int peer = accept(server,nullptr,nullptr); if (peer >= 0) sleep(10); _exit(0); }
    setenv("XDG_RUNTIME_DIR",directory,1); setenv("PIPEWIRE_REMOTE","silent-core",1);
    pw_init(nullptr,nullptr);
    alarm(6);
    const auto started = std::chrono::steady_clock::now();
    const auto result = camera_serial("missing-native-camera");
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    alarm(0);
    kill(child,SIGTERM); waitpid(child,nullptr,0); close(server); unlink(path.c_str()); rmdir(directory);
    assert(result == 0 && elapsed >= 2.5 && elapsed < 5.0);
}
