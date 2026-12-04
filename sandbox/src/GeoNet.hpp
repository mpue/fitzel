#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// The plumbing between the editor and its servers -- fitzelgeo, the local
// geometry cache, and fitzelassets, the asset library: a plain HTTP/1.1 GET over
// a socket, the server's side of one, and starting a program. Blocking on
// purpose -- every caller runs it on worker threads of its own -- and small on
// purpose: the editor talks to servers on its own machine or the LAN, never to
// the internet. Where the internet is wanted it goes through curl, run as a
// child process, which is how this project uses every program it does not link
// (ffmpeg, Blender, dotnet): no TLS library in the build, and curl is on every
// Linux and on Windows since 10.
namespace geonet {

bool init();   // sockets (WSAStartup on Windows); idempotent

struct Response {
    int status = 0;                          // 0 = no answer at all
    std::string body;
    std::map<std::string, std::string> headers;   // lower-case names
};

// GET http://host:port/path. False when nothing answered (connect refused,
// timed out, cut off); `r.status` then 0 and `err` says why.
bool get(const std::string& host, int port, const std::string& path, int timeoutSec,
         Response& r, std::string* err = nullptr);

// The same GET for an answer too big to hold: a 200's body is written to `file`
// as it arrives (any other status's body goes to `r.body`), and `progress(got,
// total)` is told on the way -- total 0 while unknown; it returns false to stop
// there. `idleSec` bounds a silence, not the whole transfer, so a big file on a
// slow line still arrives. False, and `file` incomplete, when the answer was not
// a whole 200.
bool getToFile(const std::string& host, int port, const std::string& path, const std::string& file,
               int idleSec, Response& r,
               const std::function<bool(std::uint64_t, std::uint64_t)>& progress = {},
               std::string* err = nullptr);

// `s` as a request target: every byte but letters, digits, "-._~" and '/' as
// %XX -- a file name with spaces, umlauts or a '+' in it reaches the server as it is.
std::string escapePath(const std::string& s);

// --- Serving ---------------------------------------------------------------------

using Socket = long long;   // SOCKET or fd; -1 = none
Socket listenOn(const std::string& bindAddr, int port, std::string* err);
Socket acceptOne(Socket listener);   // blocks; -1 on error
// ...or waits at most `timeoutSec` for one: -1 as well when none came, so a
// server can look at its stop flag in between. `loopback`: whether it came from
// this machine.
Socket acceptOne(Socket listener, double timeoutSec, bool* loopback = nullptr);
int    localPort(Socket listener);   // the port it listens on (after a listenOn port 0)
void   closeSocket(Socket s);

struct Request {
    std::string method, path;                  // path without the query
    std::map<std::string, std::string> query;  // decoded
};
// Read one request's head (a GET carries nothing else). False on garbage or a
// peer that went away.
bool readRequest(Socket s, Request& req, int timeoutSec = 15);
void respond(Socket s, int status, const std::string& contentType, const std::string& body,
             const std::map<std::string, std::string>& extra = {});
// A 200 whose body is `file`, read as it is sent rather than held whole. False
// when the file would not open (nothing was sent then).
bool respondFile(Socket s, const std::string& contentType, const std::string& file,
                 const std::map<std::string, std::string>& extra = {});

// --- UDP: finding servers on the network --------------------------------------------

// A datagram socket on every interface at `port` (0: any free one), allowed to
// send broadcasts and to share its port with others doing the same (several
// servers on one machine all hear a question). -1 and `err` when it would not open.
Socket udpOpen(int port, std::string* err = nullptr);
bool   udpSend(Socket s, const std::string& host, int port, const std::string& data);
// One datagram, waiting at most `timeoutSec`; false when none came.
bool   udpRecv(Socket s, double timeoutSec, std::string& data, std::string* fromHost = nullptr,
               int* fromPort = nullptr);
// Where a question to the whole network goes: 255.255.255.255 and each interface's
// own broadcast address (some routers drop the first).
std::vector<std::string> broadcastAddresses();
// This machine's address on its network, as another machine would reach it ("" for
// none); its name.
std::string lanAddress();
std::string hostName();

// --- Programs -----------------------------------------------------------------------

// Run argv[0] (looked up on the PATH) and wait for it, at most `timeoutSec`
// (then it is killed). Its stdout and stderr go to `log` (a file path) or
// nowhere. The exit code, or -1 if it would not start / was killed.
int run(const std::vector<std::string>& argv, int timeoutSec, const std::string& log = {});
// Start argv[0] and do not wait: it lives on after the caller (a server).
bool spawn(const std::vector<std::string>& argv, const std::string& log = {});

} // namespace geonet
