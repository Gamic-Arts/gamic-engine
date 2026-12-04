// The Apple WebSocket backend: NSURLSessionWebSocketTask (ws:// and wss://, the system's TLS). Callbacks
// run on the session's background queue and only touch the connection's inbox and status. ARC.
#include "net/websocket.h"

#import <Foundation/Foundation.h>

@interface GamicWsDelegate : NSObject <NSURLSessionWebSocketDelegate>
@end

@implementation GamicWsDelegate {
  @public
    std::weak_ptr<gamic::WsConnection> conn;
}
- (void)URLSession:(NSURLSession*)session
          webSocketTask:(NSURLSessionWebSocketTask*)task
    didOpenWithProtocol:(NSString*)protocol
{
    if (auto c = conn.lock())
    {
        c->status = static_cast<uint32_t>(gamic::WsStatus::Open);
    }
}
- (void)URLSession:(NSURLSession*)session
       webSocketTask:(NSURLSessionWebSocketTask*)task
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
              reason:(NSData*)reason
{
    if (auto c = conn.lock())
    {
        c->fail("closed by the server (code " + std::to_string(static_cast<long>(code)) + ")");
    }
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error
{
    if (auto c = conn.lock())
    {
        c->fail(error ? (error.localizedDescription.UTF8String
                             ? std::string(error.localizedDescription.UTF8String)
                             : std::string("connection failed"))
                      : std::string("closed"));
    }
}
@end

namespace gamic {
namespace {

std::string describe(NSError* error, const char* fallback)
{
    const char* s = error ? error.localizedDescription.UTF8String : nullptr;
    return s ? std::string(s) : std::string(fallback);
}

struct AppleWs
{
    NSURLSession* session = nil;
    NSURLSessionWebSocketTask* task = nil;
};

void receive_next(std::weak_ptr<WsConnection> weak, NSURLSessionWebSocketTask* task)
{
    [task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage* message, NSError* error) {
      auto c = weak.lock();
      if (!c)
      {
          return;
      }
      if (error)
      {
          c->fail(describe(error, "receive failed"));
          return;
      }
      if (message.type == NSURLSessionWebSocketMessageTypeString)
      {
          const char* s = message.string.UTF8String;
          c->push(s ? std::string(s) : std::string());
      }
      else
      {
          c->push(std::string(static_cast<const char*>(message.data.bytes), message.data.length));
      }
      receive_next(weak, task);
    }];
}

} // namespace

void ws_backend_start(const std::shared_ptr<WsConnection>& c)
{
    NSURL* url = [NSURL URLWithString:[NSString stringWithUTF8String:c->url.c_str()]];
    if (!url)
    {
        c->fail("not a valid URL");
        return;
    }
    GamicWsDelegate* delegate = [GamicWsDelegate new];
    delegate->conn = c;
    auto* ws = new AppleWs();
    ws->session =
        [NSURLSession sessionWithConfiguration:[NSURLSessionConfiguration ephemeralSessionConfiguration]
                                      delegate:delegate
                                 delegateQueue:nil];
    ws->task = [ws->session webSocketTaskWithURL:url];
    ws->task.maximumMessageSize = 4 * 1024 * 1024;
    c->backend = ws;
    [ws->task resume];
    receive_next(c, ws->task);
}

bool ws_backend_send(WsConnection& c, std::string_view text)
{
    auto* ws = static_cast<AppleWs*>(c.backend);
    if (!ws)
    {
        return false;
    }
    NSString* s = [[NSString alloc] initWithBytes:text.data()
                                           length:text.size()
                                         encoding:NSUTF8StringEncoding];
    if (!s)
    {
        return false;
    }
    NSURLSessionWebSocketMessage* m = [[NSURLSessionWebSocketMessage alloc] initWithString:s];
    uint32_t id = c.id;
    [ws->task sendMessage:m
        completionHandler:^(NSError* error) {
          if (error)
          {
              NSLog(@"gamic ws %u: send failed: %@", id, error.localizedDescription);
          }
        }];
    return true;
}

void ws_backend_close(WsConnection& c)
{
    auto* ws = static_cast<AppleWs*>(c.backend);
    if (!ws)
    {
        return;
    }
    [ws->task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
    [ws->session invalidateAndCancel]; // releases the delegate
    delete ws;
    c.backend = nullptr;
}

} // namespace gamic
