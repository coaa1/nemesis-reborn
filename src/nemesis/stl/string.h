#pragma once

#include "memory.h"
#ifdef _CPPUNWIND
#include "stdexcept.h"
#endif

extern "C" void __cdecl stl_string_error(const char* message);
extern "C" __declspec(noreturn) void __cdecl stl_string_terminate();

namespace stl {

struct reserve_capacity_t {};
static const reserve_capacity_t reserve_capacity = reserve_capacity_t();
struct with_exceptions_t {};
static const with_exceptions_t with_exceptions = with_exceptions_t();

class string {
public:
    typedef char value_type;
    typedef allocator<char> allocator_type;
    typedef unsigned int size_type;
    typedef int difference_type;
    typedef char& reference;
    typedef const char& const_reference;
    typedef char* pointer;
    typedef const char* const_pointer;
    typedef char* iterator;
    typedef const char* const_iterator;
    typedef stl::reverse_iterator<iterator> reverse_iterator;
    typedef stl::reverse_iterator<const_iterator> const_reverse_iterator;

    static const size_type npos = static_cast<size_type>(-1);

    string() : begin_(0), end_(0), storage_end_(0) { initialize_empty(); }

    explicit string(const allocator_type&) : begin_(0), end_(0), storage_end_(0) {
        initialize_storage(initial_storage_size_);
        *end_ = '\0';
    }

    string(const string& source) : begin_(0), end_(0), storage_end_(0) { initialize_copy(source); }

    string(const string& source, size_type position, size_type count = npos) {
        initialize_substring(source, position, count);
    }

#ifdef _CPPUNWIND
    // A copy as the units built with library exceptions make it: no room for it throws length_error
    // where the rest of the game reports the error and aborts.
    string(const string& source, with_exceptions_t) : begin_(0), end_(0), storage_end_(0) {
        const char* first = source.begin_;
        const char* last = source.end_;
        size_type bytes = static_cast<size_type>(last - first) + 1;
        if (bytes == 0)
            throw stl::length_error(string("basic_string"));
        char* buffer = static_cast<char*>(allocate_bytes(bytes));
        begin_ = buffer;
        end_ = buffer;
        storage_end_ = buffer + bytes;
        end_ = move_range(first, last, buffer);
        *end_ = '\0';
    }
#endif

    string(const char* text) : begin_(0), end_(0), storage_end_(0) { initialize_c_string(text); }

    string(const char* text, size_type count) : begin_(0), end_(0), storage_end_(0) {
        initialize_range(text, text + count);
    }

    string(const char* first, const char* last) : begin_(0), end_(0), storage_end_(0) {
        initialize_characters(first, last);
    }

    string(size_type count, char value) : begin_(0), end_(0), storage_end_(0) {
        initialize_storage(count + 1);
        fill_characters(begin_, count, value);
        end_ = begin_ + count;
        *end_ = '\0';
    }

    string(reserve_capacity_t, size_type capacity) : begin_(0), end_(0), storage_end_(0) {
        initialize_capacity(capacity);
    }

    ~string() { release_storage(); }

    string& operator=(const string& source) { return assign(source); }
    string& operator=(const char* text) { return assign(text); }
    string& operator=(char value) { return assign(1, value); }

    iterator begin() { return begin_; }
    const_iterator begin() const { return begin_; }
    iterator end() { return end_; }
    const_iterator end() const { return end_; }
    reverse_iterator rbegin() { return reverse_iterator(end_); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end_); }
    reverse_iterator rend() { return reverse_iterator(begin_); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin_); }

    size_type size() const { return static_cast<size_type>(end_ - begin_); }
    size_type length() const { return size(); }
    size_type capacity() const { return static_cast<size_type>(storage_end_ - begin_) - 1; }
    size_type max_size() const { return npos - 1; }
    bool empty() const { return begin_ == end_; }
    allocator_type get_allocator() const { return allocator_type(); }
    const char* c_str() const { return begin_; }
    const char* data() const { return begin_; }
    reference operator[](size_type position) { return begin_[position]; }
    const_reference operator[](size_type position) const { return begin_[position]; }
    reference at(size_type position) { check_element(position); return begin_[position]; }
    const_reference at(size_type position) const { check_element(position); return begin_[position]; }
    reference front() { return *begin_; }
    const_reference front() const { return *begin_; }
    reference back() { return end_[-1]; }
    const_reference back() const { return end_[-1]; }

    // Reserve deliberately reallocates so callers can also reduce unused storage.
    void reserve(size_type requested = 0) {
        if (requested == npos)
            length_error();
        size_type bytes = (requested < size() ? size() : requested) + 1;
        char* buffer = static_cast<char*>(allocate_bytes(bytes));
        char* finish = move_range(begin_, end_, buffer);
        *finish = '\0';
        replace_storage(buffer, finish, bytes);
    }

    void resize(size_type count, char value = char()) {
        if (count <= size())
            erase(begin_ + count, end_);
        else
            append(count - size(), value);
    }

    void clear() { if (begin_ != end_) { *begin_ = '\0'; end_ = begin_; } }

    string& assign(const string& source) {
        if (this != &source)
            assign(source.begin_, source.end_);
        return *this;
    }

    string& assign(const string& source, size_type position, size_type count = npos) {
        source.check_position(position);
        size_type available = source.size() - position;
        if (count > available)
            count = available;
        return assign(source.begin_ + position, source.begin_ + position + count);
    }

    string& assign(const char* text) { return assign(text, text + string_length(text)); }
    string& assign(const char* text, size_type count) { return assign(text, text + count); }

    string& assign(const char* first, const char* last) {
        char* output = begin_;
        while (first != last && output != end_)
            *output++ = *first++;
        if (first == last)
            erase(output, end_);
        else
            append(first, last);
        return *this;
    }

    string& assign(size_type count, char value) {
        size_type overwritten = count < size() ? count : size();
        fill_characters(begin_, overwritten, value);
        if (count <= size())
            erase(begin_ + count, end_);
        else
            append(count - size(), value);
        return *this;
    }

    string& append(const string& source) { return append(source.begin_, source.end_); }
    string& append(const char* text) { return append(text, text + string_length(text)); }
    string& append(const char* text, size_type count) { return append(text, text + count); }

    string& append(const string& source, size_type position, size_type count = npos) {
        source.check_position(position);
        size_type available = source.size() - position;
        if (count > available)
            count = available;
        return append(source.begin_ + position, source.begin_ + position + count);
    }

    string& append(const char* first, const char* last) {
        if (first == last)
            return *this;
        size_type count = static_cast<size_type>(last - first);
        check_growth(count);
        if (size() + count <= capacity()) {
            move_range(first + 1, last, end_ + 1);
            end_[count] = '\0';
            *end_ = *first;
            end_ += count;
        } else {
            size_type bytes = growth_storage_size(count);
            char* buffer = static_cast<char*>(allocate_bytes(bytes));
            char* finish = move_range(begin_, end_, buffer);
            finish = move_range(first, last, finish);
            *finish = '\0';
            replace_storage(buffer, finish, bytes);
        }
        return *this;
    }

    string& append(size_type count, char value) {
        check_growth(count);
        if (size() + count > capacity()) {
            size_type grown = growth_storage_size(count) - 1;
            if (grown > max_size())
                length_error();
            reserve(grown);
        }
        if (count != 0) {
            fill_characters(end_ + 1, count - 1, value);
            end_[count] = '\0';
            *end_ = value;
            end_ += count;
        }
        return *this;
    }

    void push_back(char value) {
        if (end_ + 1 == storage_end_) {
            size_type grown = growth_storage_size(1) - 1;
            if (grown > max_size())
                length_error();
            reserve(grown);
        }
        end_[1] = '\0';
        *end_++ = value;
    }

    void pop_back() { erase(end_ - 1, end_); }
    string& operator+=(const string& source) { return append(source); }
    string& operator+=(const char* source) { return append(source); }
    string& operator+=(char value) { push_back(value); return *this; }

    iterator erase(iterator position) { return erase(position, position + 1); }

    iterator erase(iterator first, iterator last) {
        if (first != last) {
            move_range(last, end_ + 1, first);
            end_ += first - last;
        }
        return first;
    }

    string& erase(size_type position = 0, size_type count = npos) {
        check_position(position);
        size_type available = size() - position;
        if (count > available)
            count = available;
        erase(begin_ + position, begin_ + position + count);
        return *this;
    }

    iterator insert(iterator position, char value) {
        size_type offset = static_cast<size_type>(position - begin_);
        insert(position, 1, value);
        return begin_ + offset;
    }

    void insert(iterator position, size_type count, char value) {
        if (count == 0)
            return;
        if (static_cast<size_type>(storage_end_ - end_) >= count + 1) {
            size_type tail = static_cast<size_type>(end_ - position);
            if (tail >= count) {
                move_range(end_ - count + 1, end_ + 1, end_ + 1);
                end_ += count;
                size_type shift = tail - count + 1;
                if (shift)
                    byte_move(position + count, position, shift);
                fill_characters(position, count, value);
            } else {
                char* old_end_plus_one = end_ + 1;
                fill_characters(old_end_plus_one, count - tail - 1, value);
                end_ += count - tail;
                move_range(position, old_end_plus_one, end_);
                end_ += tail;
                fill_characters(position, tail + 1, value);
            }
        } else {
            size_type bytes = growth_storage_size(count);
            char* buffer = static_cast<char*>(allocate_bytes(bytes));
            char* finish = move_range(begin_, position, buffer);
            fill_characters(finish, count, value);
            finish = move_range(position, end_, finish + count);
            *finish = '\0';
            replace_storage(buffer, finish, bytes);
        }
    }

    void insert(iterator position, const char* first, const char* last) {
        if (first == last)
            return;
        size_type count = static_cast<size_type>(last - first);
        if (static_cast<difference_type>(count + 1) <= storage_end_ - end_) {
            difference_type tail = end_ - position;
            char* old_end_plus_one = end_ + 1;
            if (tail >= static_cast<difference_type>(count)) {
                move_range(end_ - count + 1, old_end_plus_one, old_end_plus_one);
                end_ += count;
                size_type shift = static_cast<size_type>(tail) - count + 1;
                if (shift)
                    byte_move(position + count, position, shift);
                copy_characters(position, first, count);
            } else {
                const char* split = first + tail + 1;
                move_range(split, last, old_end_plus_one);
                end_ += count - tail;
                move_range(position, old_end_plus_one, end_);
                end_ += tail;
                copy_characters(position, first, static_cast<size_type>(split - first));
            }
        } else {
            size_type bytes = growth_storage_size(count);
            char* buffer = static_cast<char*>(allocate_bytes(bytes));
            char* finish = move_range(begin_, position, buffer);
            finish = move_range(first, last, finish);
            finish = move_range(position, end_, finish);
            *finish = '\0';
            replace_storage(buffer, finish, bytes);
        }
    }

    string& insert(size_type position, const string& source) { return insert(position, source.begin_, source.size()); }
    string& insert(size_type position, const char* text) { return insert(position, text, string_length(text)); }

    string& insert(size_type position, const char* text, size_type count) {
        check_position(position);
        insert(begin_ + position, text, text + count);
        return *this;
    }

    string& insert(size_type position, size_type count, char value) {
        check_position(position);
        insert(begin_ + position, count, value);
        return *this;
    }

    string& replace(iterator first, iterator last, const char* input, const char* input_end) {
        difference_type removed = last - first;
        difference_type supplied = input_end - input;
        size_type copied = static_cast<size_type>(removed < supplied ? removed : supplied);
        copy_characters(first, input, copied);
        if (removed >= supplied)
            erase(first + supplied, last);
        else
            insert(last, input + removed, input_end);
        return *this;
    }

    string& replace(iterator first, iterator last, const string& source) {
        return replace(first, last, source.begin_, source.end_);
    }

    string& replace(iterator first, iterator last, const char* text) {
        return replace(first, last, text, text + string_length(text));
    }

    string& replace(size_type position, size_type count, const char* text, size_type length) {
        check_position(position);
        size_type available = size() - position;
        if (count > available)
            count = available;
        if (length > max_size() || size() - count >= max_size() - length)
            length_error();
        return replace(begin_ + position, begin_ + position + count, text, text + length);
    }

    string& replace(size_type position, size_type count, const char* text) {
        return replace(position, count, text, string_length(text));
    }

    string& replace(size_type position, size_type count, const string& source) {
        return replace(position, count, source.data(), source.size());
    }

    string substr(size_type position = 0, size_type count = npos) const { return string(*this, position, count); }

    size_type copy(char* output, size_type count, size_type position = 0) const {
        check_position(position);
        size_type available = size() - position;
        if (count > available)
            count = available;
        copy_characters(output, begin_ + position, count);
        return count;
    }

    int compare(const string& other) const { return compare_ranges(begin_, end_, other.begin_, other.end_); }
    int compare(const char* text) const { return compare_ranges(begin_, end_, text, text + string_length(text)); }

    int compare(size_type position, size_type count, const string& other) const {
        check_position(position);
        size_type available = size() - position;
        if (count > available)
            count = available;
        return compare_ranges(begin_ + position, begin_ + position + count, other.begin_, other.end_);
    }

    size_type find(const char* pattern, size_type position, size_type count) const {
        // An empty pattern at end retains the library's original search convention.
        if (position + count > size())
            return npos;
        const char* candidate = begin_ + position;
        if (candidate == end_)
            return npos;
        if (count == 0)
            return position;
        while (candidate != end_) {
            while (candidate != end_ && *candidate != *pattern)
                ++candidate;
            if (candidate == end_)
                return npos;
            const char* text = candidate + 1;
            const char* matched = pattern + 1;
            const char* pattern_end = pattern + count;
            while (matched != pattern_end && text != end_ && *text == *matched) {
                ++text;
                ++matched;
            }
            if (matched == pattern_end)
                return static_cast<size_type>(candidate - begin_);
            ++candidate;
        }
        return npos;
    }

    size_type find(const string& pattern, size_type position = 0) const {
        return find(pattern.data(), position, pattern.size());
    }
    size_type find(const char* pattern, size_type position = 0) const { return find(pattern, position, string_length(pattern)); }

    size_type find(char value, size_type position = 0) const {
        if (position >= size())
            return npos;
        const char* current = begin_ + position;
        difference_type groups = (end_ - current) >> word_shift_;
        for (; groups > 0; --groups) {
            for (size_type index = 0; index != word_size_; ++index, ++current)
                if (*current == value)
                    return static_cast<size_type>(current - begin_);
        }
        difference_type remaining = end_ - current;
        if (remaining > 0 && remaining < static_cast<difference_type>(word_size_)) {
            for (; remaining; --remaining, ++current)
                if (*current == value)
                    return static_cast<size_type>(current - begin_);
        }
        return npos;
    }

    size_type rfind(const char* pattern, size_type position, size_type count) const {
        if (count > size())
            return npos;
        if (count == 0)
            return position < size() ? position : size();
        size_type last_start = size() - count;
        if (position < last_start)
            last_start = position;
        const char* limit = begin_ + last_start + count;
        const char* pattern_end = pattern + count;
        const char* last_match = limit;
        for (const char* candidate = begin_; candidate != limit; ++candidate) {
            if (*candidate != *pattern)
                continue;
            const char* text = candidate + 1;
            const char* matched = pattern + 1;
            while (matched != pattern_end && text != limit && *text == *matched) {
                ++matched;
                ++text;
            }
            if (matched == pattern_end)
                last_match = candidate;
            else if (text == limit)
                break;
        }
        return last_match == limit ? npos : static_cast<size_type>(last_match - begin_);
    }

    size_type rfind(const string& pattern, size_type position = npos) const {
        return rfind(pattern.data(), position, pattern.size());
    }
    size_type rfind(const char* pattern, size_type position = npos) const { return rfind(pattern, position, string_length(pattern)); }
    size_type rfind(char value, size_type position = npos) const {
        if (empty())
            return npos;
        size_type last = position < size() - 1 ? position : size() - 1;
        for (const char* current = begin_ + last + 1; current != begin_;)
            if (*--current == value)
                return static_cast<size_type>(current - begin_);
        return npos;
    }

    size_type find_first_of(const char* values, size_type position, size_type count) const {
        if (position >= size())
            return npos;
        for (const char* current = begin_ + position; current != end_; ++current)
            if (contains(values, count, *current))
                return static_cast<size_type>(current - begin_);
        return npos;
    }
    size_type find_first_of(const char* values, size_type position = 0) const {
        return find_first_of(values, position, string_length(values));
    }
    size_type find_first_of(const string& values, size_type position = 0) const {
        return find_first_of(values.data(), position, values.size());
    }
    size_type find_first_of(char value, size_type position = 0) const { return find(value, position); }

    size_type find_first_not_of(const char* values, size_type position, size_type count) const {
        if (position > size())
            return npos;
        const char* current = begin_ + position;
        difference_type groups = (end_ - current) >> word_shift_;
        for (; groups > 0; --groups) {
            for (size_type index = 0; index != word_size_; ++index, ++current)
                if (!contains_grouped(values, count, *current))
                    return static_cast<size_type>(current - begin_);
        }
        difference_type remaining = end_ - current;
        if (remaining > 0 && remaining < static_cast<difference_type>(word_size_)) {
            for (; remaining; --remaining, ++current)
                if (!contains_grouped(values, count, *current))
                    return static_cast<size_type>(current - begin_);
        }
        return npos;
    }

    size_type find_first_not_of(const char* values, size_type position = 0) const {
        return find_first_not_of(values, position, string_length(values));
    }
    size_type find_first_not_of(const string& values, size_type position = 0) const {
        return find_first_not_of(values.data(), position, values.size());
    }
    size_type find_first_not_of(char value, size_type position = 0) const { return find_first_not_of(&value, position, 1); }

    size_type find_last_of(const char* values, size_type position, size_type count) const {
        return find_last_membership(values, position, count, true);
    }
    size_type find_last_of(const char* values, size_type position = npos) const {
        return find_last_of(values, position, string_length(values));
    }
    size_type find_last_of(const string& values, size_type position = npos) const {
        return find_last_of(values.data(), position, values.size());
    }
    size_type find_last_of(char value, size_type position = npos) const { return rfind(value, position); }
    size_type find_last_not_of(const char* values, size_type position, size_type count) const {
        return find_last_membership(values, position, count, false);
    }
    size_type find_last_not_of(const char* values, size_type position = npos) const {
        return find_last_not_of(values, position, string_length(values));
    }
    size_type find_last_not_of(const string& values, size_type position = npos) const {
        return find_last_not_of(values.data(), position, values.size());
    }
    size_type find_last_not_of(char value, size_type position = npos) const {
        return find_last_not_of(&value, position, 1);
    }

    void swap(string& other) {
        char* temporary = begin_; begin_ = other.begin_; other.begin_ = temporary;
        temporary = end_; end_ = other.end_; other.end_ = temporary;
        temporary = storage_end_; storage_end_ = other.storage_end_; other.storage_end_ = temporary;
    }

    void* deallocate_storage() {
        // Keep ownership checks independent of preceding buffer writes.
        char* volatile owned_buffer = begin_;
        char* buffer = owned_buffer;
        size_type bytes = static_cast<size_type>(storage_end_ - buffer);
        void* result = deallocate_bytes(buffer, bytes);
        return bytes > pool_limit ? result : buffer;
    }

    void initialize_empty() {
        begin_ = 0;
        end_ = 0;
        storage_end_ = 0;
        initialize_storage(initial_storage_size_);
        *end_ = '\0';
    }

    void initialize_c_string(const char* text) {
        begin_ = 0;
        end_ = 0;
        storage_end_ = 0;
        initialize_range(text, text + string_length(text));
    }

    void initialize_substring(const string& source, size_type position, size_type count) {
        source.check_position(position);
        size_type available = source.size() - position;
        if (count > available)
            count = available;
        const char* first = source.begin_ + position;
        initialize_characters(first, first + count);
    }

    void initialize_concat(const string& first, const string& second) {
        string temporary(reserve_capacity, first.size() + second.size());
        temporary.append(first);
        temporary.append(second);
        initialize_characters(temporary.begin_, temporary.end_);
    }

    void initialize_copy(const string& source) {
        begin_ = 0;
        end_ = 0;
        storage_end_ = 0;
        initialize_range(source.begin_, source.end_);
    }

    void initialize_capacity(size_type capacity) {
        begin_ = 0;
        end_ = 0;
        storage_end_ = 0;
        initialize_storage(capacity + 1);
        *end_ = '\0';
    }

    void initialize_characters(const char* first, const char* last) {
        begin_ = 0;
        end_ = 0;
        storage_end_ = 0;
        initialize_range(first, last);
    }

    // Used by allocator-aware construction paths before characters have a lifetime.
    char* initialize_storage(size_type bytes) {
        if (bytes == 0)
            length_error();
        char* buffer = static_cast<char*>(allocate_bytes(bytes));
        begin_ = buffer;
        end_ = buffer;
        storage_end_ = buffer + bytes;
        return storage_end_;
    }

    static int compare_ranges(const char* first, const char* last, const char* other, const char* other_last) {
        difference_type length = last - first;
        difference_type other_length = other_last - other;
        size_type count = static_cast<size_type>(length < other_length ? length : other_length);
        while (count--) {
            unsigned char left = static_cast<unsigned char>(*first++);
            unsigned char right = static_cast<unsigned char>(*other++);
            if (left != right)
                return left < right ? -1 : 1;
        }
        return length < other_length ? -1 : length > other_length ? 1 : 0;
    }

private:
    static const size_type initial_storage_size_ = 8;
    static const size_type word_size_ = sizeof(unsigned int);
    static const size_type word_shift_ = 2;
    char* begin_;
    char* end_;
    char* storage_end_;

    static void length_error() { stl_string_error("basic_string"); stl_string_terminate(); }
    void check_position(size_type position) const { if (position > size()) length_error(); }
    void check_element(size_type position) const { if (position >= size()) length_error(); }
    void check_growth(size_type count) const {
        if (count > max_size() || size() > max_size() - count)
            length_error();
    }
    size_type growth_storage_size(size_type count) const {
        return size() + (size() < count ? count : size()) + 1;
    }
    static char* move_range(const char* first, const char* last, char* output) {
        if (first == last)
            return output;
        size_type count = static_cast<size_type>(last - first);
        return static_cast<char*>(byte_move(output, first, count)) + count;
    }
    static void copy_characters(char* output, const char* input, size_type count) {
        size_type words = count / word_size_;
        while (words--) {
            *static_cast<unsigned int*>(static_cast<void*>(output)) =
                *static_cast<const unsigned int*>(static_cast<const void*>(input));
            output += word_size_;
            input += word_size_;
        }
        for (size_type bytes = count % word_size_; bytes; --bytes)
            *output++ = *input++;
    }
    static void fill_characters(char* output, size_type count, char value) {
        byte_fill(output, static_cast<unsigned char>(value), count);
    }
    void initialize_range(const char* first, const char* last) {
        initialize_storage(static_cast<size_type>(last - first) + 1);
        end_ = move_range(first, last, begin_);
        *end_ = '\0';
    }
    void release_storage() { deallocate_storage(); }
    void replace_storage(char* buffer, char* finish, size_type bytes) {
        release_storage();
        begin_ = buffer;
        end_ = finish;
        storage_end_ = buffer + bytes;
    }
    static bool contains_grouped(const char* values, size_type count, char value) {
        const char* limit = values + count;
        difference_type groups = (limit - values) >> word_shift_;
        for (; groups > 0; --groups) {
            for (size_type index = 0; index != word_size_; ++index, ++values)
                if (*values == value)
                    return true;
        }
        difference_type remaining = limit - values;
        if (remaining > 0 && remaining < static_cast<difference_type>(word_size_)) {
            for (; remaining; --remaining, ++values)
                if (*values == value)
                    return true;
        }
        return false;
    }
    static bool contains(const char* values, size_type count, char value) {
        const char* limit = values + count;
        for (; values != limit; ++values)
            if (*values == value)
                return true;
        return false;
    }
    size_type find_last_membership(const char* values, size_type position, size_type count, bool membership) const {
        if (empty())
            return npos;
        size_type last = position < size() - 1 ? position : size() - 1;
        for (const char* current = begin_ + last + 1; current != begin_;)
            if (contains(values, count, *--current) == membership)
                return static_cast<size_type>(current - begin_);
        return npos;
    }
};

inline bool operator==(const string& left, const string& right) { return left.size() == right.size() && left.compare(right) == 0; }
inline bool operator!=(const string& left, const string& right) { return !(left == right); }
inline bool operator<(const string& left, const string& right) { return left.compare(right) < 0; }
inline bool operator>(const string& left, const string& right) { return right < left; }
inline bool operator<=(const string& left, const string& right) { return !(right < left); }
inline bool operator>=(const string& left, const string& right) { return !(left < right); }
inline bool operator==(const string& left, const char* right) {
    return left.size() == string_length(right) && left.compare(right) == 0;
}
inline bool operator==(const char* left, const string& right) { return right == left; }
inline bool operator!=(const string& left, const char* right) { return !(left == right); }
inline bool operator!=(const char* left, const string& right) { return !(left == right); }
inline bool operator<(const string& left, const char* right) { return left.compare(right) < 0; }
inline bool operator<(const char* left, const string& right) { return right.compare(left) > 0; }
inline bool operator>(const string& left, const char* right) { return right < left; }
inline bool operator>(const char* left, const string& right) { return right < left; }
inline bool operator<=(const string& left, const char* right) { return !(right < left); }
inline bool operator<=(const char* left, const string& right) { return !(right < left); }
inline bool operator>=(const string& left, const char* right) { return !(left < right); }
inline bool operator>=(const char* left, const string& right) { return !(left < right); }
inline void swap(string& left, string& right) {
    string saved(left);
    left.assign(right);
    right.assign(saved);
}

inline string operator+(const string& left, const string& right) {
    string result(reserve_capacity, left.size() + right.size());
    result.append(left);
    result.append(right);
    return string(result);
}
inline string operator+(const string& left, const char* right) {
    const string::size_type rightLength = string_length(right);
    string result(reserve_capacity, left.size() + rightLength);
    result.append(left);
    result.append(right, right + rightLength);
    return string(result);
}
inline string operator+(const char* left, const string& right) {
    const string::size_type leftLength = string_length(left);
    string result(reserve_capacity, leftLength + right.size());
    result.append(left, left + leftLength);
    result.append(right);
    return string(result);
}
inline string operator+(const string& left, char right) {
    string result(reserve_capacity, left.size() + 1);
    result.append(left);
    result.push_back(right);
    return string(result);
}
inline string operator+(char left, const string& right) {
    string result(reserve_capacity, right.size() + 1);
    result.push_back(left);
    result.append(right);
    return string(result);
}

} // namespace stl
