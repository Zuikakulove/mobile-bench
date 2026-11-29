#import "MBBenchmarkBridge.h"

#include <exception>
#include <memory>
#include <string>

#include "mobilebench/runner.h"
#include "mobilebench/version.h"

namespace {

std::string ToStd(NSString *s) { return s ? std::string(s.UTF8String ?: "") : std::string(); }

NSString *ToNS(const std::string &s) {
  return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding] ?: @"";
}

NSString *ErrorJson(NSString *message) {
  NSData *data = [NSJSONSerialization dataWithJSONObject:@{@"error" : message ?: @"unknown"} options:0 error:nil];
  return data ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : @"{\"error\":\"unknown\"}";
}

}  // namespace

namespace {
constexpr bool SameString(const char *a, const char *b) {
  return *a == *b && (*a == '\0' || SameString(a + 1, b + 1));
}
}  // namespace

// 文字列リテラルで定義し (静的な初期化にする)、core の値と同じことをコンパイル時に確かめる
NSString *const MBInterruptLeftForeground = @"left_foreground";
static_assert(SameString(mb::kInterruptLeftForeground, "left_foreground"),
              "MBInterruptLeftForeground must match mb::kInterruptLeftForeground");

@implementation MBBenchmarkBridge {
  std::unique_ptr<mb::Runner> _runner;
}

- (instancetype)initWithDeviceInfo:(NSDictionary<NSString *, NSString *> *)deviceInfo
                        scratchDir:(NSString *)scratchDir
                       diagnostics:(BOOL)diagnostics {
  if ((self = [super init])) {
    mb::RunConfig config;
    config.scratch_dir = ToStd(scratchDir);
    config.diagnostics = diagnostics;
    for (NSString *key in deviceInfo) {
      config.device[ToStd(key)] = ToStd(deviceInfo[key]);
    }
    _runner = std::make_unique<mb::Runner>(std::move(config));
  }
  return self;
}

- (NSString *)runWithProgress:(MBProgressHandler)progress {
  NSDictionary<NSString *, NSString *> * (^provider)(void) = self.conditionProvider;
  if (provider) {
    _runner->set_condition_probe([provider]() {
      mb::Conditions out;
      @autoreleasepool {
        NSDictionary<NSString *, NSString *> *dict = provider();
        for (NSString *key in dict) {
          out[ToStd(key)] = ToStd(dict[key]);
        }
      }
      return out;
    });
  }
  try {
    const std::string json = _runner->run_json([progress](const mb::Progress &p) {
      if (progress) {
        progress(p.step, p.total_steps, p.test_index, p.test_count, ToNS(p.test_name), ToNS(p.phase), p.wait_ms,
                 p.wait_limit_ms, p.attempt);
      }
    });
    _runner->set_condition_probe(nullptr);
    return ToNS(json);
  } catch (const std::exception &e) {
    _runner->set_condition_probe(nullptr);
    return ErrorJson(@(e.what()));
  } catch (...) {
    _runner->set_condition_probe(nullptr);
    return ErrorJson(@"unknown native error");
  }
}

- (void)cancel {
  _runner->cancel();
}

- (void)interruptWithReason:(NSString *)reason {
  _runner->interrupt(ToStd(reason));
}

- (void)noteTouch {
  _runner->note_touch();
}

+ (NSString *)benchmarkVersion {
  return @(mb::kBenchmarkVersion);
}

@end
