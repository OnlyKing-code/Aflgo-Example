#include "http_target.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace {

using KvMap = std::unordered_map<std::string, std::string>;

bool split_message(const std::string &input, std::string &header_blob, std::string &body) {
  const std::string crlf_marker = "\r\n\r\n";
  size_t pos = input.find(crlf_marker);
  if (pos != std::string::npos) {
    header_blob = input.substr(0, pos);
    body = input.substr(pos + crlf_marker.size());
    return true;
  }

  const std::string lf_marker = "\n\n";
  pos = input.find(lf_marker);
  if (pos != std::string::npos) {
    header_blob = input.substr(0, pos);
    body = input.substr(pos + lf_marker.size());
    return true;
  }

  const std::string mixed_marker = "\n\r\n";
  pos = input.find(mixed_marker);
  if (pos != std::string::npos) {
    header_blob = input.substr(0, pos);
    body = input.substr(pos + mixed_marker.size());
    return true;
  }

  return false;
}

std::string trim(std::string value) {
  while (!value.empty() && (value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) {
    value.pop_back();
  }
  size_t start = 0;
  while (start < value.size() && (value[start] == ' ' || value[start] == '\t')) {
    ++start;
  }
  return value.substr(start);
}

std::string lower_copy(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

std::string header_value(const Request &request, const std::string &name) {
  std::string needle = lower_copy(name);
  for (const Header &header : request.headers) {
    if (lower_copy(header.name) == needle) {
      return header.value;
    }
  }
  return "";
}

int header_count(const Request &request, const std::string &name) {
  std::string needle = lower_copy(name);
  int count = 0;
  for (const Header &header : request.headers) {
    if (lower_copy(header.name) == needle) {
      ++count;
    }
  }
  return count;
}

bool has_query_flag(const Request &request, const std::string &flag) {
  return request.query.find(flag) != std::string::npos;
}

std::vector<std::string> split_with_delim(const std::string &input, char delim) {
  std::vector<std::string> out;
  std::string token;
  std::istringstream stream(input);
  while (std::getline(stream, token, delim)) {
    out.push_back(token);
  }
  return out;
}

KvMap parse_kv_pairs(const std::string &input, char pair_delim, char kv_delim) {
  KvMap out;
  for (const std::string &piece : split_with_delim(input, pair_delim)) {
    if (piece.empty()) {
      continue;
    }
    size_t eq = piece.find(kv_delim);
    if (eq == std::string::npos) {
      continue;
    }
    std::string key = trim(piece.substr(0, eq));
    std::string value = trim(piece.substr(eq + 1));
    if (!key.empty()) {
      out[key] = value;
    }
  }
  return out;
}

std::string query_value(const Request &request, const std::string &name) {
  KvMap query_kv = parse_kv_pairs(request.query, '&', '=');
  auto it = query_kv.find(name);
  if (it == query_kv.end()) {
    return "";
  }
  return it->second;
}

std::string cookie_value(const Request &request, const std::string &name) {
  KvMap cookies = parse_kv_pairs(header_value(request, "Cookie"), ';', '=');
  auto it = cookies.find(name);
  if (it == cookies.end()) {
    return "";
  }
  return it->second;
}

bool is_digits(const std::string &value) {
  if (value.empty()) {
    return false;
  }
  return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
    return std::isdigit(ch) != 0;
  });
}

unsigned int checksum8(const std::string &value) {
  unsigned int sum = 0;
  for (unsigned char ch : value) {
    sum += static_cast<unsigned int>(ch);
  }
  return sum & 0xffu;
}

void handle_login(const Request &request) {
  const std::string auth = header_value(request, "Authorization");
  if (request.method == "POST" && auth.rfind("Basic ", 0) == 0 && request.body.find("letmein") != std::string::npos) {
    bug_null_deref();
  }

  if (header_count(request, "Host") >= 2 && has_query_flag(request, "fail=open-sesame")) {
    bug_abort();
  }
}

void handle_upload(const Request &request) {
  const std::string length = header_value(request, "Content-Length");
  if (request.method == "POST" && length == "64" && request.body.rfind("MAGIC", 0) == 0) {
    bug_oob_stack_write();
  }

  if (header_value(request, "X-Debug") == "compress" && request.body.find("ZLIB") != std::string::npos) {
    bug_use_after_free();
  }
}

void handle_config(const Request &request) {
  KvMap body_kv = parse_kv_pairs(request.body, ';', '=');
  if (header_value(request, "If-Match").rfind("W/\"", 0) == 0 && query_value(request, "apply") == "1" &&
      query_value(request, "dry") == "0" && body_kv["mode"] == "safe" && body_kv["stage"] == "prod" &&
      body_kv["toggle"] == "all" && checksum8(request.body) == 0x5a) {
    bug_heap_oob_write();
  }

  if (header_count(request, "X-Feature") >= 3 && body_kv["window"] == "-1" && request.body.find("[[") != std::string::npos) {
    bug_oob_stack_write();
  }
}

void handle_batch(const Request &request) {
  std::vector<std::string> commands = split_with_delim(request.body, '\n');
  for (std::string &command : commands) {
    command = trim(command);
  }

  size_t non_empty = 0;
  for (const std::string &command : commands) {
    if (!command.empty()) {
      ++non_empty;
    }
  }

  if (header_value(request, "X-Batch-Mode") == "txn" && query_value(request, "commit") == "1" && non_empty >= 4 &&
      request.body.find("BEGIN") != std::string::npos && request.body.find("COMMIT") != std::string::npos &&
      request.body.find("FREE cache") != std::string::npos && header_count(request, "X-Route") >= 2) {
    bug_use_after_free();
  }

  if (header_value(request, "X-Batch-Mode") == "replay" && cookie_value(request, "role") == "operator" &&
      query_value(request, "stage") == "shadow" && request.body.find("PATCH /admin") != std::string::npos) {
    const std::string expected = header_value(request, "X-Batch-Checksum");
    if (is_digits(expected)) {
      try {
        if (static_cast<unsigned int>(std::stoul(expected)) == checksum8(request.body)) {
          bug_heap_oob_write();
        }
      } catch (...) {
      }
    }
  }
}

void handle_trace(const Request &request) {
  if (header_value(request, "X-Trace").size() == 16 && header_value(request, "X-Span").size() == 8 &&
      query_value(request, "node") == "edge" && query_value(request, "depth") == "2" &&
      cookie_value(request, "sid").size() >= 6 && request.body.find("chain=alpha>beta>gamma") != std::string::npos) {
    bug_bad_function_pointer();
  }

  if (header_value(request, "X-Codec") == "rle" && query_value(request, "inflate") == "1" &&
      header_value(request, "X-Debug") == "trace-decode") {
    std::vector<std::string> chunks = split_with_delim(request.body, ';');
    if (chunks.size() >= 5 && request.body.find("A12") != std::string::npos && request.body.find("B0") != std::string::npos) {
      bug_uncaught_exception();
    }
  }
}

void handle_session(const Request &request) {
  const std::string auth = header_value(request, "Authorization");
  if (auth.rfind("Bearer ", 0) != 0) {
    return;
  }

  const std::string token = auth.substr(7);
  std::vector<std::string> token_parts = split_with_delim(token, '.');
  if (query_value(request, "kdf") == "pbkdf2" && query_value(request, "refresh") == "0" &&
      header_value(request, "X-Nonce").size() == 5 && is_digits(header_value(request, "X-Nonce")) &&
      token_parts.size() == 3 && token_parts[0].size() == 4 && token_parts[1].size() == 4 && token_parts[2].size() == 4 &&
      request.body.find("rotate=true") != std::string::npos) {
    bug_divide_by_zero();
  }

  if (header_value(request, "X-Session-Mode") == "legacy" && query_value(request, "refresh") == "1" &&
      request.body.find("grant=admin") != std::string::npos && checksum8(token) == 0x42) {
    bug_null_deref();
  }
}

void handle_admin(const Request &request) {
  if (header_value(request, "X-Debug") == "1" && has_query_flag(request, "mode=canary")) {
    bug_bad_function_pointer();
  }

  if (header_value(request, "Authorization") == "Token zero" && request.body.find("0000") != std::string::npos) {
    bug_divide_by_zero();
  }
}

void handle_chunk(const Request &request) {
  if (lower_copy(header_value(request, "Transfer-Encoding")) == "chunked" && request.body.find("0;boom=") != std::string::npos) {
    bug_abort();
  }

  if (request.body.find("FFFFFFFF\r\n") != std::string::npos) {
    bug_bad_function_pointer();
  }
}

}  // namespace

bool parse_request(const std::string &input, Request &request, std::string &error) {
  std::string header_blob;
  if (!split_message(input, header_blob, request.body)) {
    error = "missing header terminator";
    return false;
  }

  std::istringstream stream(header_blob);
  std::string line;
  if (!std::getline(stream, line)) {
    error = "missing request line";
    return false;
  }
  line = trim(line);

  std::istringstream first(line);
  if (!(first >> request.method >> request.path >> request.version)) {
    error = "bad request line";
    return false;
  }

  size_t query_pos = request.path.find('?');
  if (query_pos != std::string::npos) {
    request.query = request.path.substr(query_pos + 1);
    request.path = request.path.substr(0, query_pos);
  }

  if (request.version != "HTTP/1.1") {
    error = "unsupported version";
    return false;
  }

  while (std::getline(stream, line)) {
    line = trim(line);
    if (line.empty()) {
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string::npos) {
      error = "malformed header";
      return false;
    }
    Header header;
    header.name = trim(line.substr(0, colon));
    header.value = trim(line.substr(colon + 1));
    request.headers.push_back(header);
  }

  if (header_count(request, "Host") == 0) {
    error = "host required";
    return false;
  }

  const std::string content_length = header_value(request, "Content-Length");
  if (!content_length.empty()) {
    try {
      size_t expected = static_cast<size_t>(std::stoul(content_length));
      if (request.body.size() != expected) {
        error = "body size mismatch";
        return false;
      }
    } catch (...) {
      error = "invalid content length";
      return false;
    }
  }

  return true;
}

int process_request(const std::string &input) {
  Request request;
  std::string error;
  if (!parse_request(input, request, error)) {
    return 1;
  }

  if (request.method == "GET" && request.path == "/echo") {
    if (header_value(request, "X-Debug") == "reflect" && request.body.find("panic") != std::string::npos) {
      bug_null_deref();
    }
    return 0;
  }

  if (request.path == "/login") {
    handle_login(request);
    return 0;
  }

  if (request.path == "/upload") {
    handle_upload(request);
    return 0;
  }

  if (request.path == "/admin") {
    handle_admin(request);
    return 0;
  }

  if (request.path == "/config" && request.method == "PUT") {
    handle_config(request);
    return 0;
  }

  if (request.path == "/batch" && request.method == "POST") {
    handle_batch(request);
    return 0;
  }

  if (request.path == "/trace") {
    handle_trace(request);
    return 0;
  }

  if (request.path == "/session") {
    handle_session(request);
    return 0;
  }

  if (request.path == "/chunk") {
    handle_chunk(request);
    return 0;
  }

  if (header_count(request, "X-Route") >= 8 && has_query_flag(request, "trap=yes")) {
    bug_divide_by_zero();
  }

  return 0;
}
