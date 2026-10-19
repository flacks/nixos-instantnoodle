#include "focus-client.h"
#include <cassert>
#include <cstdlib>
#include <string>
using namespace mobile_camera;
int main() {
    char directory[] = "/tmp/camera-client-XXXXXX";
    assert(mkdtemp(directory));
    const std::string path = std::string(directory) + "/camera.sock";
    const int server = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un address{}; address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.c_str(), path.size()+1);
    assert(bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    assert(listen(server, 1) == 0);
    {
        FocusClient client(path);
        Packet request{}; request.mode=1; request.trigger=1;
        assert(client.update(request,true) == 3); // New tap cannot inherit focus.
        const int peer = accept(server,nullptr,nullptr); assert(peer >= 0);
        Packet command{};
        assert(recv(peer,&command,sizeof(command),0) == sizeof(command));
        assert(valid_request(command));
        Packet reply=command; reply.ack=command.sequence; reply.state=2;
        assert(send(peer,&reply,sizeof(reply),MSG_NOSIGNAL) == sizeof(reply));
        request.trigger=0;
        assert(client.update(request,true) == 4);
        // A generation invalidation must revoke the earlier focused result.
        reply.ack=0; reply.state=0;
        assert(send(peer,&reply,sizeof(reply),MSG_NOSIGNAL) == sizeof(reply));
        assert(client.update(request,true) == 3);
        // A second tap on the same ROI still gets a distinct command cookie.
        request.trigger=1;
        assert(client.update(request,true) == 3);
        Packet latest{};
        for (int i=0;i<3;i++) assert(recv(peer,&latest,sizeof(latest),0) == sizeof(latest));
        assert(latest.sequence > command.sequence);
        // A late result for the first tap cannot complete the second tap.
        reply.ack=command.sequence;
        assert(send(peer,&reply,sizeof(reply),MSG_NOSIGNAL) == sizeof(reply));
        assert(client.update(request,true) == 3);
        close(peer);
        assert(client.update(request,true) == 3);
    }
    close(server); unlink(path.c_str()); rmdir(directory);
}
