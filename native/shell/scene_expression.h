#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string>

namespace rondo::scene {

class Expression {
 public:
  using Variable = std::function<float(const std::string&)>;
  Expression(const std::string& text, const Variable& variable) : text_(text), p_(text_.c_str()), variable_(variable) {}

  float eval(bool* valid) {
    float v = sum();
    space();
    *valid = ok_ && *p_ == 0 && std::isfinite(v);
    return *valid ? v : 0;
  }

 private:
  void space() { while (*p_ && isspace((unsigned char)*p_)) p_++; }
  std::string identifier() {
    space();
    const char* start = p_;
    while (isalnum((unsigned char)*p_) || *p_ == '_' || *p_ == '.') p_++;
    return std::string(start, p_ - start);
  }
  float primary() {
    space();
    if (*p_ == '(') {
      p_++;
      float v = sum();
      space();
      if (*p_ != ')') ok_ = false;
      else p_++;
      return v;
    }
    if (isalpha((unsigned char)*p_) || *p_ == '_') {
      std::string name = identifier();
      space();
      if (*p_ != '(') return variable_(name);
      p_++;
      float a = sum(), b = 0, c = 0;
      space();
      if (*p_ == ',') { p_++; b = sum(); }
      space();
      if (*p_ == ',') { p_++; c = sum(); }
      space();
      if (*p_ != ')') ok_ = false;
      else p_++;
      if (name == "min") return std::min(a, b);
      if (name == "max") return std::max(a, b);
      if (name == "if") return a != 0 ? b : c;
      ok_ = false;
      return 0;
    }
    char* end = nullptr;
    float v = strtof(p_, &end);
    if (end == p_) {
      ok_ = false;
      return 0;
    }
    p_ = end;
    return v;
  }
  float unary() {
    space();
    if (*p_ == '+') { p_++; return unary(); }
    if (*p_ == '-') { p_++; return -unary(); }
    return primary();
  }
  float product() {
    float v = unary();
    for (;;) {
      space();
      if (*p_ == '*') { p_++; v *= unary(); }
      else if (*p_ == '/') {
        p_++;
        float d = unary();
        if (d == 0) ok_ = false, v = 0;
        else v /= d;
      } else return v;
    }
  }
  float sum() {
    float v = product();
    for (;;) {
      space();
      if (*p_ == '+') { p_++; v += product(); }
      else if (*p_ == '-') { p_++; v -= product(); }
      else return v;
    }
  }

  std::string text_;
  const char* p_;
  Variable variable_;
  bool ok_ = true;
};

}  // namespace rondo::scene
