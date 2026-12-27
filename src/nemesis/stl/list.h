#pragma once

#include "memory.h"
#include "algorithm.h"

namespace stl {

namespace detail {

#pragma pack(push, 2)
struct list_node_base {
    list_node_base* next;
    list_node_base* previous;
};

template<class T>
struct list_node : list_node_base {
    T value;
};
#pragma pack(pop)

template<class T, class Reference, class Pointer>
struct list_iterator {
    typedef bidirectional_iterator_tag iterator_category;
    typedef T value_type;
    typedef stl::ptrdiff_t difference_type;
    typedef Pointer pointer;
    typedef Reference reference;
    typedef list_iterator<T, Reference, Pointer> self_type;

    list_node_base* node;

    list_iterator() {}
    explicit list_iterator(list_node_base* value) : node(value) {}
    template<class R>
    list_iterator(const list_iterator<T, R, T*>& source) : node(source.node) {}
    reference operator*() const { return static_cast<list_node<T>*>(node)->value; }
    pointer operator->() const { return &operator*(); }
    self_type& operator++() { node = node->next; return *this; }
    self_type operator++(int) { self_type saved(*this); ++*this; return saved; }
    self_type& operator--() { node = node->previous; return *this; }
    self_type operator--(int) { self_type saved(*this); --*this; return saved; }
    template<class R, class P>
    bool operator==(const list_iterator<T, R, P>& other) const { return node == other.node; }
    template<class R, class P>
    bool operator!=(const list_iterator<T, R, P>& other) const { return node != other.node; }
};

}

template<class T, class Allocator = allocator<T> >
class list {
public:
    typedef T value_type;
    typedef Allocator allocator_type;
    typedef T& reference;
    typedef const T& const_reference;
    typedef T* pointer;
    typedef const T* const_pointer;
    typedef stl::size_t size_type;
    typedef stl::ptrdiff_t difference_type;
    typedef detail::list_iterator<T, T&, T*> iterator;
    typedef detail::list_iterator<T, const T&, const T*> const_iterator;
    typedef stl::reverse_iterator<iterator> reverse_iterator;
    typedef stl::reverse_iterator<const_iterator> const_reverse_iterator;

    list() : header_(0) { initialize(); }
    explicit list(size_type count, const T& value = T()) : header_(0) {
        initialize();
        insert(end(), count, value);
    }
    template<class InputIterator>
    list(InputIterator first, InputIterator last, typename enable_if<!is_integral<InputIterator>::value>::type* = 0) : header_(0) {
        initialize();
        insert(end(), first, last);
    }
    list(const list& source) : header_(0) {
        initialize();
        insert(end(), source.begin(), source.end());
    }
    ~list() {
        clear();
        deallocate_bytes(header_, sizeof(node_type));
    }

    list& operator=(const list& source) {
        if (this == &source)
            return *this;
        iterator destination = begin();
        const_iterator current = source.begin();
        while (destination != end() && current != source.end()) {
            *destination = *current;
            ++destination;
            ++current;
        }
        if (current == source.end())
            erase(destination, end());
        else
            insert(end(), current, source.end());
        return *this;
    }

    iterator begin() { return iterator(header_->next); }
    const_iterator begin() const { return const_iterator(header_->next); }
    iterator end() { return iterator(header_); }
    const_iterator end() const { return const_iterator(header_); }
    reverse_iterator rbegin() { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
    reverse_iterator rend() { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }
    bool empty() const { return header_->next == header_; }
    size_type size() const {
        size_type count = 0;
        for (const_iterator current = begin(); current != end(); ++current)
            ++count;
        return count;
    }
    size_type max_size() const { return size_type(-1) / sizeof(node_type); }
    allocator_type get_allocator() const { return allocator_type(); }
    reference front() { return *begin(); }
    const_reference front() const { return *begin(); }
    reference back() { return *--end(); }
    const_reference back() const { return *--end(); }

    iterator insert(iterator position, const T& value) { return insert_node(position, value); }
    void insert(iterator position, size_type count, const T& value) {
        for (; count; --count)
            insert_node(position, value);
    }
    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type insert(iterator position, InputIterator first, InputIterator last) {
        for (; first != last; ++first)
            insert_node(position, *first);
    }
    iterator erase(iterator position) { return erase_node(position); }
    iterator erase(iterator first, iterator last) {
        while (first != last)
            first = erase_node(first);
        return last;
    }
    void push_front(const T& value) { insert(begin(), value); }
    void push_back(const T& value) { insert(end(), value); }
    void pop_front() { erase(begin()); }
    void pop_back() { erase(--end()); }
    void clear() {
        base_type* current = header_->next;
        while (current != header_) {
            base_type* volatile released = current;
            base_type* next = current->next;
            destroy(&static_cast<node_type*>(current)->value);
            deallocate_bytes(released, sizeof(node_type));
            current = next;
        }
        header_->next = header_;
        header_->previous = header_;
    }
    void resize(size_type count, const T& value = T()) {
        iterator current = begin();
        while (count && current != end()) { --count; ++current; }
        if (count)
            insert(end(), count, value);
        else
            erase(current, end());
    }
    void assign(size_type count, const T& value) {
        iterator current = begin();
        while (count && current != end()) {
            *current = value;
            ++current;
            --count;
        }
        if (count)
            insert(end(), count, value);
        else
            erase(current, end());
    }
    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type assign(InputIterator first, InputIterator last) {
        clear();
        insert(end(), first, last);
    }
    void swap(list& other) { stl::swap(header_, other.header_); }

    void splice(iterator position, list& other) {
        if (!other.empty())
            transfer(position.node, other.header_->next, other.header_);
    }
    void splice(iterator position, list&, iterator element) {
        iterator next = element;
        ++next;
        if (position != element && position != next)
            transfer(position.node, element.node, next.node);
    }
    void splice(iterator position, list&, iterator first, iterator last) {
        if (first != last)
            transfer(position.node, first.node, last.node);
    }
    void remove(const T& value) {
        iterator current = begin();
        while (current != end()) {
            iterator next = current;
            ++next;
            if (*current == value)
                erase(current);
            current = next;
        }
    }
    template<class Predicate>
    void remove_if(Predicate predicate) {
        iterator current = begin();
        while (current != end()) {
            iterator next = current;
            ++next;
            if (predicate(*current))
                erase(current);
            current = next;
        }
    }
    void unique() { unique(equal_to<T>()); }
    template<class Predicate>
    void unique(Predicate equivalent) {
        if (empty())
            return;
        iterator previous = begin();
        iterator current = previous;
        while (++current != end()) {
            if (equivalent(*previous, *current))
                current = erase(current), current = previous;
            else
                previous = current;
        }
    }
    void reverse() {
        base_type* current = header_;
        do {
            stl::swap(current->next, current->previous);
            current = current->previous;
        } while (current != header_);
    }
    void merge(list& source) { merge(source, less<T>()); }
    template<class Compare>
    void merge(list& source, Compare compare) {
        if (this == &source)
            return;
        iterator destination = begin();
        iterator current = source.begin();
        while (destination != end() && current != source.end()) {
            if (compare(*current, *destination)) {
                iterator next = current;
                ++next;
                transfer(destination.node, current.node, next.node);
                current = next;
            } else {
                ++destination;
            }
        }
        if (current != source.end())
            transfer(header_, current.node, source.header_);
    }
    void sort() { sort(less<T>()); }
    template<class Compare>
    void sort(Compare compare) {
        if (empty() || header_->next->next == header_)
            return;
        list carry;
        list bins[merge_bin_count];
        size_type used = 0;
        while (!empty()) {
            carry.splice(carry.begin(), *this, begin());
            size_type index = 0;
            while (index != used && !bins[index].empty()) {
                bins[index].merge(carry, compare);
                carry.swap(bins[index++]);
            }
            carry.swap(bins[index]);
            if (index == used)
                ++used;
        }
        for (size_type i = 1; i < used; ++i)
            bins[i].merge(bins[i - 1], compare);
        swap(bins[used - 1]);
    }

    static iterator insert_node(iterator position, const T& value) {
        node_type* node = static_cast<node_type*>(allocate_bytes(sizeof(node_type)));
        construct(&node->value, value);
        base_type* previous = position.node->previous;
        node->next = position.node;
        node->previous = previous;
        previous->next = node;
        position.node->previous = node;
        return iterator(node);
    }

    static iterator erase_node(iterator position) {
        base_type* node = position.node;
        base_type* volatile released = node;
        base_type* next = node->next;
        base_type* previous = node->previous;
        previous->next = next;
        next->previous = previous;
        destroy(&static_cast<node_type*>(node)->value);
        deallocate_bytes(released, sizeof(node_type));
        return iterator(next);
    }

    void initialize_empty() {
        header_ = 0;
        initialize();
    }

private:
    enum { merge_bin_count = 64 };
    typedef detail::list_node_base base_type;
    typedef detail::list_node<T> node_type;
    base_type* header_;

    void initialize() {
        base_type* node = static_cast<base_type*>(allocate_bytes(sizeof(node_type)));
        node->next = node;
        node->previous = node;
        header_ = node;
    }

    static void transfer(base_type* position, base_type* first, base_type* last) {
        if (position == last)
            return;
        last->previous->next = position;
        first->previous->next = last;
        position->previous->next = first;
        base_type* previous = position->previous;
        position->previous = last->previous;
        last->previous = first->previous;
        first->previous = previous;
    }
};

template<class T, class A>
inline bool operator==(const list<T, A>& left, const list<T, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class T, class A>
inline bool operator!=(const list<T, A>& left, const list<T, A>& right) { return !(left == right); }
template<class T, class A>
inline bool operator<(const list<T, A>& left, const list<T, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class T, class A>
inline bool operator>(const list<T, A>& left, const list<T, A>& right) { return right < left; }
template<class T, class A>
inline bool operator<=(const list<T, A>& left, const list<T, A>& right) { return !(right < left); }
template<class T, class A>
inline bool operator>=(const list<T, A>& left, const list<T, A>& right) { return !(left < right); }
template<class T, class A>
inline void swap(list<T, A>& left, list<T, A>& right) { left.swap(right); }

}
