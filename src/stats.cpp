#include "stats.h"

#include <cstdio>
#include <vector>

namespace hammer {
namespace {

std::string format_number(double value, const char* unit) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.2f%s", value, unit);
  return buffer;
}

std::string pad_left(const std::string& text, size_t width) {
  if (text.size() >= width) return text;
  return std::string(width - text.size(), ' ') + text;
}

struct PercentileRow {
  const char* label;
  double p;
};

const std::vector<PercentileRow>& short_spectrum() {
  static const std::vector<PercentileRow> rows = {
      {"50%", 50.0}, {"75%", 75.0}, {"90%", 90.0}, {"99%", 99.0}, {"99.9%", 99.9}};
  return rows;
}

const std::vector<PercentileRow>& full_spectrum() {
  static const std::vector<PercentileRow> rows = {
      {"50%", 50.0},   {"75%", 75.0},   {"90%", 90.0},       {"95%", 95.0},
      {"97.5%", 97.5}, {"99%", 99.0},   {"99.9%", 99.9},     {"99.99%", 99.99},
      {"99.999%", 99.999}};
  return rows;
}

}

void Stats::merge(const Stats& other) {
  latency.merge(other.latency);
  dispatch_lag.merge(other.dispatch_lag);
  scheduler_lag.merge(other.scheduler_lag);
  requests += other.requests;
  bytes_read += other.bytes_read;
  non_2xx += other.non_2xx;
  connect_errors += other.connect_errors;
  read_errors += other.read_errors;
  write_errors += other.write_errors;
  timeouts += other.timeouts;
  behind_schedule += other.behind_schedule;
}

std::string format_duration(double nanoseconds) {
  if (nanoseconds < 1'000.0) return format_number(nanoseconds, "ns");
  if (nanoseconds < 1'000'000.0) return format_number(nanoseconds / 1'000.0, "us");
  if (nanoseconds < 1'000'000'000.0) return format_number(nanoseconds / 1'000'000.0, "ms");
  return format_number(nanoseconds / 1'000'000'000.0, "s");
}

std::string format_bytes(double bytes) {
  if (bytes < 1024.0) return format_number(bytes, "B");
  if (bytes < 1024.0 * 1024.0) return format_number(bytes / 1024.0, "KB");
  if (bytes < 1024.0 * 1024.0 * 1024.0) return format_number(bytes / (1024.0 * 1024.0), "MB");
  return format_number(bytes / (1024.0 * 1024.0 * 1024.0), "GB");
}

void print_banner(const Config& config) {
  std::printf("Running %ds test @ %s\n", config.duration_s, config.raw_url.c_str());
  if (config.paced) {
    std::printf("  %d threads, %d connections, %s @ %llu req/s\n", config.threads,
                config.connections, config.open_loop ? "open loop" : "closed loop",
                static_cast<unsigned long long>(config.rate));
  } else {
    std::printf("  %d threads, %d connections, closed loop\n", config.threads,
                config.connections);
  }
  std::fflush(stdout);
}

void print_report(const Config& config, const Stats& stats, double elapsed_seconds) {
  const std::vector<PercentileRow>& rows =
      config.print_latency ? full_spectrum() : short_spectrum();

  std::printf("\n%s\n", config.open_loop ? "Latency (corrected)" : "Latency (closed loop)");
  for (const PercentileRow& row : rows) {
    const double value = static_cast<double>(stats.latency.percentile(row.p));
    std::printf("%s %s\n", pad_left(row.label, 8).c_str(),
                pad_left(format_duration(value), 10).c_str());
  }
  std::printf("%s %s\n", pad_left("max", 8).c_str(),
              pad_left(format_duration(static_cast<double>(stats.latency.max())), 10).c_str());

  const double seconds = elapsed_seconds > 0.0 ? elapsed_seconds : 1e-9;
  std::printf("\n  %llu requests in %.2fs, %s read\n",
              static_cast<unsigned long long>(stats.requests), elapsed_seconds,
              format_bytes(static_cast<double>(stats.bytes_read)).c_str());
  std::printf("  Requests/sec %14.2f\n", static_cast<double>(stats.requests) / seconds);
  std::printf("  Transfer/sec %14s\n",
              format_bytes(static_cast<double>(stats.bytes_read) / seconds).c_str());
  std::printf("  Socket errors  connect %llu, read %llu, write %llu, timeout %llu\n",
              static_cast<unsigned long long>(stats.connect_errors),
              static_cast<unsigned long long>(stats.read_errors),
              static_cast<unsigned long long>(stats.write_errors),
              static_cast<unsigned long long>(stats.timeouts));
  if (stats.non_2xx > 0) {
    std::printf("  Non-2xx responses %llu\n", static_cast<unsigned long long>(stats.non_2xx));
  }

  if (config.paced) {
    const double mean_lag = stats.dispatch_lag.mean();
    std::printf("  Dispatch lag   mean %s, max %s, %llu requests behind schedule\n",
                format_duration(mean_lag).c_str(),
                format_duration(static_cast<double>(stats.dispatch_lag.max())).c_str(),
                static_cast<unsigned long long>(stats.behind_schedule));

    const double scheduler_mean = stats.scheduler_lag.mean();
    if (stats.scheduler_lag.count() > 0 && scheduler_mean > 10'000'000.0) {
      std::printf(
          "\n  warning: hammer was %s late dispatching requests that had an idle\n"
          "  connection waiting, so these numbers describe hammer's own bottleneck\n"
          "  rather than the server's. Lower --rate or add threads.\n",
          format_duration(scheduler_mean).c_str());
    } else if (stats.requests > 0 && stats.behind_schedule * 10 > stats.requests) {
      std::printf(
          "\n  note: %llu of %llu requests departed late because every connection was\n"
          "  still waiting on the server, not because hammer fell behind. The server\n"
          "  cannot sustain %llu req/s; the corrected latencies above account for it.\n",
          static_cast<unsigned long long>(stats.behind_schedule),
          static_cast<unsigned long long>(stats.requests),
          static_cast<unsigned long long>(config.rate));
    }
  }
  std::fflush(stdout);
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);

  for (char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned char>(c));
          out += buffer;
        } else {
          out.push_back(c);
        }
    }
  }
  return out;
}

void print_json(const Config& config, const Stats& stats, double elapsed_seconds) {
  const double seconds = elapsed_seconds > 0.0 ? elapsed_seconds : 1e-9;

  std::printf("{");
  std::printf("\"version\":\"%s\",", json_escape(version_string()).c_str());

  std::printf("\"config\":{");
  std::printf("\"url\":\"%s\",", json_escape(config.raw_url).c_str());
  std::printf("\"method\":\"%s\",", json_escape(config.method).c_str());
  std::printf("\"connections\":%d,", config.connections);
  std::printf("\"threads\":%d,", config.threads);
  std::printf("\"duration_s\":%d,", config.duration_s);
  std::printf("\"timeout_ms\":%d,", config.timeout_ms);
  std::printf("\"rate\":%llu,", static_cast<unsigned long long>(config.rate));
  std::printf("\"paced\":%s,", config.paced ? "true" : "false");
  std::printf("\"corrected\":%s,", config.open_loop ? "true" : "false");
  std::printf("\"headers\":[");
  for (size_t i = 0; i < config.headers.size(); ++i) {
    std::printf("%s\"%s\"", i == 0 ? "" : ",", json_escape(config.headers[i]).c_str());
  }
  std::printf("]},");

  static const double points[] = {50.0, 75.0, 90.0, 95.0, 99.0, 99.9, 99.99};
  static const char* const names[] = {"p50", "p75", "p90", "p95", "p99", "p99_9", "p99_99"};

  std::printf("\"latency_ns\":{");
  for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); ++i) {
    std::printf("\"%s\":%llu,", names[i],
                static_cast<unsigned long long>(stats.latency.percentile(points[i])));
  }
  std::printf("\"min\":%llu,", static_cast<unsigned long long>(stats.latency.min()));
  std::printf("\"max\":%llu,", static_cast<unsigned long long>(stats.latency.max()));
  std::printf("\"mean\":%.1f", stats.latency.mean());
  std::printf("},");

  std::printf("\"throughput\":{");
  std::printf("\"requests\":%llu,", static_cast<unsigned long long>(stats.requests));
  std::printf("\"elapsed_s\":%.3f,", elapsed_seconds);
  std::printf("\"requests_per_sec\":%.2f,", static_cast<double>(stats.requests) / seconds);
  std::printf("\"bytes_read\":%llu,", static_cast<unsigned long long>(stats.bytes_read));
  std::printf("\"bytes_per_sec\":%.2f", static_cast<double>(stats.bytes_read) / seconds);
  std::printf("},");

  std::printf("\"errors\":{");
  std::printf("\"connect\":%llu,", static_cast<unsigned long long>(stats.connect_errors));
  std::printf("\"read\":%llu,", static_cast<unsigned long long>(stats.read_errors));
  std::printf("\"write\":%llu,", static_cast<unsigned long long>(stats.write_errors));
  std::printf("\"timeout\":%llu,", static_cast<unsigned long long>(stats.timeouts));
  std::printf("\"non_2xx\":%llu", static_cast<unsigned long long>(stats.non_2xx));
  std::printf("},");

  std::printf("\"dispatch_lag_ns\":{");
  std::printf("\"mean\":%.1f,", stats.dispatch_lag.mean());
  std::printf("\"max\":%llu,", static_cast<unsigned long long>(stats.dispatch_lag.max()));
  std::printf("\"p99\":%llu,", static_cast<unsigned long long>(stats.dispatch_lag.percentile(99)));
  std::printf("\"scheduler_mean\":%.1f,", stats.scheduler_lag.mean());
  std::printf("\"behind_schedule\":%llu", static_cast<unsigned long long>(stats.behind_schedule));
  std::printf("}");

  std::printf("}\n");
  std::fflush(stdout);
}

}
