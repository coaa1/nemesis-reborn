#pragma once

#include "memory.h"
#include "algorithm.h"

namespace stl {

template<class T, class Allocator = allocator<T> >
class vector {
public:
    typedef T value_type;
    typedef Allocator allocator_type;
    typedef T* pointer;
    typedef const T* const_pointer;
    typedef T& reference;
    typedef const T& const_reference;
    typedef T* iterator;
    typedef const T* const_iterator;
    typedef stl::size_t size_type;
    typedef stl::ptrdiff_t difference_type;
    typedef stl::reverse_iterator<iterator> reverse_iterator;
    typedef stl::reverse_iterator<const_iterator> const_reverse_iterator;

    vector() : begin_(0), end_(0), capacity_end_(0) {}

    explicit vector(size_type count, const T& value = T()) : begin_(0), end_(0), capacity_end_(0) {
        initialize_fill(count, value);
    }

    void initialize_fill(size_type count, const T& value) {
        begin_ = 0;
        end_ = 0;
        capacity_end_ = 0;
        allocate_storage(count);
        pointer current = begin_;
        for (size_type i = 0; i != count; ++i, ++current)
            construct(current, value);
        end_ = current;
    }

    template<class InputIterator>
    vector(InputIterator first, InputIterator last, typename enable_if<!is_integral<InputIterator>::value>::type* = 0)
        : begin_(0), end_(0), capacity_end_(0) {
        for (; first != last; ++first)
            push_back(*first);
    }

    // The copy takes the source's size before it clears its own pointers, as STLport's base does with the size it is given.
    vector(const vector& source) : vector(source.size(), source, copy_tag()) {}

private:
    struct copy_tag {};

    vector(size_type count, const vector& source, copy_tag) : begin_(0), end_(0), capacity_end_(0) {
        allocate_storage(count);
        if (scalar_transfer()) {                         // STLport's trivial copy: the end follows from what memmove returns
            const_pointer first = source.begin_;
            const_pointer last = source.end_;
            if (first == last) {
                end_ = begin_;
                return;
            }
            size_type bytes = byte_distance(first, last);
            unsigned char* moved = static_cast<unsigned char*>(::memmove(begin_, first, bytes));
            end_ = static_cast<pointer>(static_cast<void*>(moved + bytes));
            return;
        }
        pointer destination = begin_;
        for (const_iterator current = source.begin_; current != source.end_; ++current, ++destination)
            construct(destination, *current);
        end_ = destination;
    }

public:
    ~vector() {
        destroy(begin_, end_);
        release_storage();
    }

    vector& operator=(const vector& source) {
        if (this == &source)
            return *this;
        size_type count = source.size();
        if (count > capacity()) {
            pointer storage = allocate(count);
            pointer finish = uninitialized_copy_range(source.begin_, source.end_, storage);
            destroy(begin_, end_);
            release_storage();
            begin_ = storage;
            end_ = finish;
            capacity_end_ = storage + count;
        } else if (size() >= count) {
            pointer finish = assign_range(source.begin_, source.end_, begin_);
            destroy(finish, end_);
            end_ = finish;
        } else {
            const_pointer split = source.begin_ + size();
            assign_range(source.begin_, split, begin_);
            end_ = uninitialized_copy_range(split, source.end_, end_);
        }
        end_ = begin_ + count;
        return *this;
    }

    iterator begin() { return begin_; }
    const_iterator begin() const { return begin_; }
    iterator end() { return end_; }
    const_iterator end() const { return end_; }
    reverse_iterator rbegin() { return reverse_iterator(end_); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end_); }
    reverse_iterator rend() { return reverse_iterator(begin_); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin_); }
    size_type size() const { return static_cast<size_type>(end_ - begin_); }
    size_type capacity() const { return static_cast<size_type>(capacity_end_ - begin_); }
    bool empty() const { return begin_ == end_; }
    size_type max_size() const { return size_type(-1) / sizeof(T); }
    allocator_type get_allocator() const { return allocator_type(); }
    reference operator[](size_type index) { return begin_[index]; }
    const_reference operator[](size_type index) const { return begin_[index]; }
    reference at(size_type index) { return begin_[index]; }
    const_reference at(size_type index) const { return begin_[index]; }
    reference front() { return *begin_; }
    const_reference front() const { return *begin_; }
    reference back() { return end_[-1]; }
    const_reference back() const { return end_[-1]; }
    pointer data() { return begin_; }
    const_pointer data() const { return begin_; }

    void reserve(size_type requested) {
        if (requested <= capacity())
            return;
        const size_type count = size();
        pointer storage;
        if (begin_) {                                    // as STLport: an empty vector without storage copies nothing
            storage = allocate(requested);
            uninitialized_copy_range(begin_, end_, storage);
            destroy(begin_, end_);
            release_storage();
        } else {
            storage = allocate(requested);
        }
        begin_ = storage;
        end_ = storage + count;
        capacity_end_ = storage + requested;
    }

    void push_back(const T& value) {
        if (end_ != capacity_end_) {
            construct(end_, value);
            ++end_;
        } else {
            reallocate_insert(end_, value, 1, true);
        }
    }

    void pop_back() { destroy(--end_); }

    // One element goes in the way the original library does it: the last element is copied one place up,
    // the rest are moved backwards, and only a full vector reallocates.
    iterator insert(iterator position, const T& value) {
        difference_type offset = position - begin_;
        if (end_ != capacity_end_) {
            if (position == end_) {
                construct(end_, value);
                ++end_;
            } else {
                construct(end_, *(end_ - 1));
                ++end_;
                T saved(value);
                stl::copy_backward(position, end_ - 2, end_ - 1);
                *position = saved;
            }
        } else {
            reallocate_insert(position, value, 1);
        }
        return begin_ + offset;
    }

    void insert(iterator position, size_type count, const T& value) {
        if (count == 0)
            return;
        if (static_cast<size_type>(capacity_end_ - end_) < count) {
            reallocate_insert(position, value, count);
            return;
        }
        T saved(value);
        pointer old_end = end_;
        size_type tail = static_cast<size_type>(old_end - position);
        if (tail > count) {
            uninitialized_copy_range(old_end - count, old_end, old_end);
            end_ += count;
            assign_backward(position, old_end - count, old_end);
            for (size_type i = 0; i != count; ++i)
                position[i] = saved;
        } else {
            size_type extra = count - tail;
            for (size_type i = 0; i != extra; ++i, ++end_)
                construct(end_, saved);
            end_ = uninitialized_copy_range(position, old_end, end_);
            for (; position != old_end; ++position)
                *position = saved;
        }
    }

    // A range of elements of the same type goes in all at once, as the library inserts forward iterators.
    void insert(iterator position, pointer first, pointer last) { insert_range(position, first, last); }
    void insert(iterator position, const_pointer first, const_pointer last) { insert_range(position, first, last); }

    void insert_range(iterator position, const_pointer first, const_pointer last) {
        if (first == last)
            return;
        size_type count = static_cast<size_type>(last - first);
        if (static_cast<size_type>(capacity_end_ - end_) >= count) {
            size_type tail = static_cast<size_type>(end_ - position);
            pointer old_end = end_;
            if (tail > count) {
                uninitialized_copy_range(end_ - count, end_, end_);
                end_ += count;
                assign_backward(position, old_end - count, old_end);
                assign_range(first, last, position);
            } else {
                const_pointer middle = first + tail;
                uninitialized_copy_range(middle, last, end_);
                end_ += count - tail;
                uninitialized_copy_range(position, old_end, end_);
                end_ += tail;
                assign_range(first, middle, position);
            }
            return;
        }
        size_type old_size = size();
        size_type new_capacity = old_size + (old_size < count ? count : old_size);
        pointer storage = allocate(new_capacity);
        pointer finish = uninitialized_copy_range(begin_, position, storage);
        finish = uninitialized_copy_range(first, last, finish);
        finish = uninitialized_copy_range(position, end_, finish);
        destroy(begin_, end_);
        release_storage();
        begin_ = storage;
        end_ = finish;
        capacity_end_ = storage + new_capacity;
    }

    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type insert(iterator position, InputIterator first, InputIterator last) {
        difference_type offset = position - begin_;
        for (; first != last; ++first, ++offset)
            insert(begin_ + offset, size_type(1), *first);
    }

    iterator erase(iterator position) {
        assign_range(position + 1, end_, position);
        destroy(end_ - 1, end_);
        --end_;
        return position;
    }

    iterator erase(iterator first, iterator last) {
        pointer finish = assign_range(last, end_, first);
        destroy(finish, end_);
        end_ = finish;
        return first;
    }

    void clear() { destroy(begin_, end_); end_ = begin_; }
    void resize(size_type count, const T& value = T()) {
        if (count < size()) {
            destroy(begin_ + count, end_);
            end_ = begin_ + count;
        } else {
            insert(end_, count - size(), value);
        }
    }

    void assign(size_type count, const T& value) {
        T saved(value);
        clear();
        insert(end_, count, saved);
    }

    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type assign(InputIterator first, InputIterator last) {
        clear();
        insert(end_, first, last);
    }

    void swap(vector& other) {
        stl::swap(begin_, other.begin_);
        stl::swap(end_, other.end_);
        stl::swap(capacity_end_, other.capacity_end_);
    }

    // Shared by fill insertion and append so their capacity policy stays identical.
    void reallocate_insert(iterator position, const T& value, size_type count, bool discard_tail = false) {
        size_type old_size = size();
        size_type new_capacity = old_size + (old_size < count ? count : old_size);
        pointer storage = allocate(new_capacity);
        pointer finish = uninitialized_copy_range(begin_, position, storage);
        for (size_type i = 0; i != count; ++i, ++finish)
            construct(finish, value);
        if (!discard_tail)
            finish = uninitialized_copy_range(position, end_, finish);
        destroy(begin_, end_);
        release_storage();
        begin_ = storage;
        end_ = finish;
        capacity_end_ = storage + new_capacity;
    }

    // Leaves pointer values intact for owners whose storage is released separately.
    void release_storage() {
        if (begin_)
            deallocate_bytes(begin_, capacity() * sizeof(T));
    }

private:
    pointer begin_;
    pointer end_;
    pointer capacity_end_;

    static pointer allocate(size_type count) {
        return count ? static_cast<pointer>(allocate_bytes(count * sizeof(T))) : 0;
    }

    void allocate_storage(size_type count) {
        begin_ = allocate(count);
        end_ = begin_;
        capacity_end_ = begin_ + count;
    }

    static bool scalar_transfer() {
        return !__is_class(T) && !__is_union(T) && sizeof(T) == sizeof(unsigned);
    }

    static pointer uninitialized_copy_range(const_pointer first, const_pointer last, pointer destination) {
        if (scalar_transfer()) {
            size_type bytes = byte_distance(first, last);
            if (bytes)
                byte_move(destination, first, bytes);
            unsigned char* finish = static_cast<unsigned char*>(static_cast<void*>(destination)) + bytes;
            return static_cast<pointer>(static_cast<void*>(finish));
        }
        const_pointer volatile current = first;
        for (; current != last; ++current, ++destination)
            construct(destination, *current);
        return destination;
    }

    static pointer assign_range(const_pointer first, const_pointer last, pointer destination) {
        if (scalar_transfer()) {
            size_type count = static_cast<size_type>(last - first);
            size_type bytes = byte_distance(first, last);
            if (bytes)
                byte_move(destination, first, bytes);
            return destination + count;
        }
        difference_type count = last - first;
        for (; count > 0; --count, ++first, ++destination)
            *destination = *first;
        return destination;
    }

    static void assign_backward(pointer first, pointer last, pointer destination_end) {
        if (scalar_transfer()) {
            difference_type count = last - first;
            if (count > 0)
                byte_move(destination_end - count, first, count * sizeof(T));
            return;
        }
        for (difference_type count = last - first; count > 0; --count)
            *--destination_end = *--last;
    }
};

template<class T, class A>
inline bool operator==(const vector<T, A>& left, const vector<T, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class T, class A>
inline bool operator!=(const vector<T, A>& left, const vector<T, A>& right) { return !(left == right); }
template<class T, class A>
inline bool operator<(const vector<T, A>& left, const vector<T, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class T, class A>
inline bool operator>(const vector<T, A>& left, const vector<T, A>& right) { return right < left; }
template<class T, class A>
inline bool operator<=(const vector<T, A>& left, const vector<T, A>& right) { return !(right < left); }
template<class T, class A>
inline bool operator>=(const vector<T, A>& left, const vector<T, A>& right) { return !(left < right); }
template<class T, class A>
inline void swap(vector<T, A>& left, vector<T, A>& right) { left.swap(right); }

}
