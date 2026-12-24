#pragma once

// The standard exceptions as the library declares them; only units built with exception handling throw them.
namespace stl {

class string;

class exception {
public:
    exception() : what_(0), do_free_(0) {}
    virtual ~exception() {}
    virtual const char* what() const { return what_ ? what_ : "Unknown exception"; }

private:
    const char* what_;
    int do_free_;
};

// An exception that keeps its own copy of the message, cut to 255 characters.
class named_exception : public exception {
public:
    explicit named_exception(const string& message);
    virtual const char* what() const { return name_; }

private:
    enum { name_size = 256 };
    char name_[name_size];
};

class logic_error : public named_exception {
public:
    explicit logic_error(const string& message) : named_exception(message) {}
};

class length_error : public logic_error {
public:
    explicit length_error(const string& message);
};


}
