// The Apple WebSocket backend: NSURLSessionWebSocketTask (ws:// and wss://, the system's TLS). Callbacks
// run on the session's background queue and only touch the connection's inbox and status. ARC.
#include "net/websocket.h"

#import <Foundation/Foundation.h>

@interface GamicWsDelegate : NSObject <NSURLSessionWebSocketDelegate>
@end

@implementation GamicWsDelegate {
@public
    std::weak_ptr<gamic::WsConnection> owner;
}
- (void)URLSession:(NSURLSession*)session
          webSocketTask:(NSURLSessionWebSocketTask*)task
    didOpenWithProtocol:(NSString*)protocol
{
    if (auto connection = owner.lock())
    {
        connection->status = static_cast<uint32_t>(gamic::WsStatus::Open);
    }
}
- (void)URLSession:(NSURLSession*)session
       webSocketTask:(NSURLSessionWebSocketTask*)task
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
              reason:(NSData*)reason
{
    if (auto connection = owner.lock())
    {
        connection->fail("closed by the server (code " + std::to_string(static_cast<long>(code)) + ")");
    }
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error
{
    if (auto connection = owner.lock())
    {
        if (!error)
        {
            connection->fail("closed");
            return;
        }
        const char* text = error.localizedDescription.UTF8String;
        connection->fail(text ? text : "connection failed");
    }
}
@end

namespace gamic {
namespace {

std::string describe(NSError* error, const char* fallback)
{
    const char* text = error ? error.localizedDescription.UTF8String : nullptr;
    return text ? std::string(text) : std::string(fallback);
}

struct AppleWs
{
    NSURLSession* session = nil;
    NSURLSessionWebSocketTask* task = nil;
};

void receive_next(std::weak_ptr<WsConnection> weak, NSURLSessionWebSocketTask* task)
{
    [task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage* message, NSError* error) {
      auto connection = weak.lock();
      if (!connection)
      {
          return;
      }
      if (error)
      {
          connection->fail(describe(error, "receive failed"));
          return;
      }
      if (message.type == NSURLSessionWebSocketMessageTypeString)
      {
          const char* text = message.string.UTF8String;
          connection->push(text ? std::string(text) : std::string());
      }
      else
      {
          connection->push(std::string(static_cast<const char*>(message.data.bytes), message.data.length));
      }
      receive_next(weak, task);
    }];
}

} // namespace

void ws_backend_start(const std::shared_ptr<WsConnection>& connection)
{
    NSURL* url = [NSURL URLWithString:[NSString stringWithUTF8String:connection->url.c_str()]];
    if (!url)
    {
        connection->fail("not a valid URL");
        return;
    }
    GamicWsDelegate* delegate = [GamicWsDelegate new];
    delegate->owner = connection;
    auto* socket = new AppleWs();
    socket->session =
        [NSURLSession sessionWithConfiguration:[NSURLSessionConfiguration ephemeralSessionConfiguration]
                                      delegate:delegate
                                 delegateQueue:nil];
    socket->task = [socket->session webSocketTaskWithURL:url];
    socket->task.maximumMessageSize = 4 * 1024 * 1024;
    connection->backend = socket;
    [socket->task resume];
    receive_next(connection, socket->task);
}

bool ws_backend_send(WsConnection& connection, std::string_view text)
{
    auto* socket = static_cast<AppleWs*>(connection.backend);
    if (!socket)
    {
        return false;
    }
    NSString* string = [[NSString alloc] initWithBytes:text.data()
                                                length:text.size()
                                              encoding:NSUTF8StringEncoding];
    if (!string)
    {
        return false;
    }
    NSURLSessionWebSocketMessage* message = [[NSURLSessionWebSocketMessage alloc] initWithString:string];
    uint32_t id = connection.id;
    [socket->task sendMessage:message
            completionHandler:^(NSError* error) {
              if (error)
              {
                  NSLog(@"gamic ws %u: send failed: %@", id, error.localizedDescription);
              }
            }];
    return true;
}

void ws_backend_close(WsConnection& connection)
{
    auto* socket = static_cast<AppleWs*>(connection.backend);
    if (!socket)
    {
        return;
    }
    [socket->task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
    [socket->session invalidateAndCancel]; // releases the delegate
    delete socket;
    connection.backend = nullptr;
}

} // namespace gamic
