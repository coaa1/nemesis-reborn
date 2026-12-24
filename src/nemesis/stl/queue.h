#pragma once

#include "vector.h"
#include "deque.h"

namespace stl {

template<class T, class Container = deque<T> >
class queue {
public:
    typedef T value_type;
    typedef Container container_type;
    typedef typename Container::size_type size_type;
    queue() : container_() {}
    explicit queue(const Container& container) : container_(container) {}
    bool empty() const { return container_.empty(); }
    size_type size() const { return container_.size(); }
    T& front() { return container_.front(); }
    const T& front() const { return container_.front(); }
    T& back() { return container_.back(); }
    const T& back() const { return container_.back(); }
    void push(const T& value) { container_.push_back(value); }
    void pop() { container_.pop_front(); }
    bool operator==(const queue& other) const { return container_ == other.container_; }
    bool operator!=(const queue& other) const { return container_ != other.container_; }
    bool operator<(const queue& other) const { return container_ < other.container_; }
    bool operator>(const queue& other) const { return other < *this; }
    bool operator<=(const queue& other) const { return !(other < *this); }
    bool operator>=(const queue& other) const { return !(*this < other); }
protected:
    Container container_;
};

template<class T, class Container = vector<T>, class Compare = less<typename Container::value_type> >
class priority_queue : private Compare {
public:
    typedef T value_type;
    typedef Container container_type;
    typedef typename Container::size_type size_type;

    priority_queue() : Compare(), container_() {}
    explicit priority_queue(const Compare& compare) : Compare(compare), container_() {}
    priority_queue(const Compare& compare, const Container& container) : Compare(compare), container_(container) {
        stl::make_heap(container_.begin(), container_.end(), comparator());
    }
    template<class InputIterator>
    priority_queue(InputIterator first, InputIterator last, const Compare& compare = Compare())
        : Compare(compare), container_(first, last) {
        stl::make_heap(container_.begin(), container_.end(), comparator());
    }

    bool empty() const { return container_.empty(); }
    size_type size() const { return container_.size(); }
    const T& top() const { return container_.front(); }
    void push(const T& value) {
        container_.push_back(value);
        typedef typename Container::difference_type difference_type;
        detail::push_heap(container_.begin(), difference_type(container_.size() - 1), difference_type(0),
                          container_.back(), comparator());
    }
    void pop() {
        typename Container::iterator last = container_.end() - 1;
        detail::pop_heap(container_.begin(), last, last, *last, comparator());
        container_.pop_back();
    }

protected:
    Container container_;

private:
    Compare& comparator() { return *this; }
};

}
