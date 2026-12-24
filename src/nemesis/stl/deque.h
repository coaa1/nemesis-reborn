#pragma once

#include "memory.h"
#include "algorithm.h"

namespace stl {

namespace detail {

template<class T, class Reference, class Pointer>
struct deque_iterator {
    typedef random_access_iterator_tag iterator_category;
    typedef T value_type;
    typedef stl::ptrdiff_t difference_type;
    typedef Pointer pointer;
    typedef Reference reference;
    typedef deque_iterator<T, Reference, Pointer> self_type;

    pointer current;
    pointer first;
    pointer last;
    T** node;

    enum { block_bytes = 128, block_size = sizeof(T) < block_bytes ? block_bytes / sizeof(T) : 1 };

    deque_iterator() : current(0), first(0), last(0), node(0) {}
    template<class R, class P>
    deque_iterator(const deque_iterator<T, R, P>& source)
        : current(source.current), first(source.first), last(source.last), node(source.node) {}
    reference operator*() const { return *current; }
    pointer operator->() const { return current; }
    reference operator[](difference_type offset) const { return *(*this + offset); }

    void set_node(T** selected) {
        node = selected;
        first = *selected;
        last = first + block_size;
    }

    self_type& operator++() {
        ++current;
        if (current == last) {
            set_node(node + 1);
            current = first;
        }
        return *this;
    }
    self_type operator++(int) { self_type saved(*this); ++*this; return saved; }
    self_type& operator--() {
        if (current == first) {
            set_node(node - 1);
            current = last;
        }
        --current;
        return *this;
    }
    self_type operator--(int) { self_type saved(*this); --*this; return saved; }
    pointer advance(difference_type distance) {
        difference_type offset = (current - first) + distance;
        if (offset >= 0 && offset < block_size) {
            current += distance;
            return current;
        } else {
            difference_type node_offset = offset > 0 ? offset / block_size : (offset + 1) / block_size - 1;
            set_node(node + node_offset);
            current = first + (offset - node_offset * block_size);
            return first;
        }
    }
    self_type& operator+=(difference_type distance) { advance(distance); return *this; }
    self_type& operator-=(difference_type distance) { return *this += -distance; }
    self_type operator+(difference_type distance) const { self_type result(*this); return result += distance; }
    self_type operator-(difference_type distance) const { self_type result(*this); return result -= distance; }
    template<class R, class P>
    difference_type operator-(const deque_iterator<T, R, P>& other) const {
        return block_size * (node - other.node - 1) + (current - first) + (other.last - other.current);
    }
    template<class R, class P>
    bool operator==(const deque_iterator<T, R, P>& other) const { return current == other.current; }
    template<class R, class P>
    bool operator!=(const deque_iterator<T, R, P>& other) const { return current != other.current; }
    template<class R, class P>
    bool operator<(const deque_iterator<T, R, P>& other) const {
        return node == other.node ? current < other.current : node < other.node;
    }
    template<class R, class P>
    bool operator>(const deque_iterator<T, R, P>& other) const { return other < *this; }
    template<class R, class P>
    bool operator<=(const deque_iterator<T, R, P>& other) const { return !(other < *this); }
    template<class R, class P>
    bool operator>=(const deque_iterator<T, R, P>& other) const { return !(*this < other); }
};

template<class T, class R, class P>
inline deque_iterator<T, R, P> operator+(ptrdiff_t distance, const deque_iterator<T, R, P>& iterator) {
    return iterator + distance;
}

}

// A range of a deque is copied a counted number of elements at a time, the way the original library copies random-access ranges.
template<class T, class R, class P, class Output>
inline Output copy(detail::deque_iterator<T, R, P> first, detail::deque_iterator<T, R, P> last, Output out) {
    for (ptrdiff_t count = last - first; count > 0; --count) {
        *out = *first;
        ++first;
        ++out;
    }
    return out;
}
template<class T, class R, class P, class Output>
inline Output copy_backward(detail::deque_iterator<T, R, P> first, detail::deque_iterator<T, R, P> last, Output out) {
    for (ptrdiff_t count = last - first; count > 0; --count) {
        --last;
        --out;
        *out = *last;
    }
    return out;
}

template<class T, class Allocator = allocator<T> >
class deque {
public:
    typedef T value_type;
    typedef Allocator allocator_type;
    typedef T& reference;
    typedef const T& const_reference;
    typedef T* pointer;
    typedef const T* const_pointer;
    typedef stl::size_t size_type;
    typedef stl::ptrdiff_t difference_type;
    typedef detail::deque_iterator<T, T&, T*> iterator;
    typedef detail::deque_iterator<T, const T&, const T*> const_iterator;
    typedef stl::reverse_iterator<iterator> reverse_iterator;
    typedef stl::reverse_iterator<const_iterator> const_reverse_iterator;
    struct storage_only {};

    deque() : begin_(), end_(), map_(0), map_size_(0) { initialize_map(0); }
    explicit deque(size_type count, const T& value = T()) : begin_(), end_(), map_(0), map_size_(0) {
        initialize_map(count);
        for (iterator current = begin_; current != end_; ++current)
            construct(current.current, value);
    }
    deque(storage_only, size_type count) : begin_(), end_(), map_(0), map_size_(0) { initialize_map(count); }
    template<class InputIterator>
    deque(InputIterator first, InputIterator last, typename enable_if<!is_integral<InputIterator>::value>::type* = 0)
        : begin_(), end_(), map_(0), map_size_(0) {
        initialize_map(0);
        for (; first != last; ++first)
            push_back(*first);
    }
    deque(const deque& source) : begin_(), end_(), map_(0), map_size_(0) {
        initialize_map(source.size());
        iterator destination = begin_;
        for (const_iterator current = source.begin(); current != source.end(); ++current, ++destination)
            construct(destination.current, *current);
    }
    ~deque() {
        destroy_range(begin_, end_);
        if (map_) {
            deallocate_nodes(begin_.node, end_.node + 1);
            deallocate_bytes(map_, map_size_ * sizeof(pointer));
        }
    }
    deque& operator=(const deque& source) {
        const size_type length = size();
        if (this != &source) {
            if (length >= source.size()) {
                erase(stl::copy(source.begin(), source.end(), begin_), end_);
            } else {
                const_iterator middle = source.begin() + static_cast<difference_type>(length);
                stl::copy(source.begin(), middle, begin_);
                insert(end_, middle, source.end());
            }
        }
        return *this;
    }

    iterator begin() { return begin_; }
    const_iterator begin() const { return const_iterator(begin_); }
    iterator end() { return end_; }
    const_iterator end() const { return const_iterator(end_); }
    reverse_iterator rbegin() { return reverse_iterator(end_); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
    reverse_iterator rend() { return reverse_iterator(begin_); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }
    size_type size() const { return static_cast<size_type>(end_ - begin_); }
    bool empty() const { return begin_ == end_; }
    size_type max_size() const { return size_type(-1) / sizeof(T); }
    allocator_type get_allocator() const { return allocator_type(); }
    reference operator[](size_type index) { return begin_[index]; }
    const_reference operator[](size_type index) const { return begin()[index]; }
    reference at(size_type index) { return (*this)[index]; }
    const_reference at(size_type index) const { return (*this)[index]; }
    reference front() { return *begin_; }
    const_reference front() const { return *begin_; }
    reference back() { return *--iterator(end_); }
    const_reference back() const { return *--const_iterator(end_); }

    void push_back(const T& value) {
        if (end_.current != end_.last - 1) {
            construct(end_.current, value);
            ++end_.current;
        } else {
            push_back_aux(value);
        }
    }
    void push_front(const T& value) {
        if (begin_.current != begin_.first) {
            construct(begin_.current - 1, value);
            --begin_.current;
        } else {
            push_front_aux(value);
        }
    }
    void pop_front() {
        destroy(begin_.current);
        if (begin_.current != begin_.last - 1) {
            ++begin_.current;
        } else {
            deallocate_block(begin_.first);
            begin_.set_node(begin_.node + 1);
            begin_.current = begin_.first;
        }
    }
    void pop_back() {
        if (end_.current == end_.first) {
            deallocate_block(end_.first);
            end_.set_node(end_.node - 1);
            end_.current = end_.last;
        }
        destroy(--end_.current);
    }

    iterator insert(iterator position, const T& value) {
        if (position.current == begin_.current) {
            push_front(value);
            return begin_;
        } else if (position.current == end_.current) {
            push_back(value);
            iterator last = end_;
            --last;
            return last;
        } else {
            return insert_aux(position, value);
        }
    }

    void insert(iterator position, size_type count, const T& value) { fill_insert(position, count, value); }

    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type insert(iterator position, InputIterator first, InputIterator last) {
        range_insert(position, first, last, typename iterator_traits<InputIterator>::iterator_category());
    }

    iterator erase(iterator position) {
        iterator next = position;
        ++next;
        difference_type index = position - begin_;
        if (static_cast<size_type>(index) < (size() >> 1)) {
            stl::copy_backward(begin_, position, next);
            pop_front();
        } else {
            stl::copy(next, end_, position);
            pop_back();
        }
        return begin_ + index;
    }
    iterator erase(iterator first, iterator last) {
        if (first == begin_ && last == end_) {
            clear();
            return end_;
        }
        difference_type count = last - first;
        difference_type before = first - begin_;
        if (before < (static_cast<difference_type>(size()) - count) / 2) {
            stl::copy_backward(begin_, first, last);
            iterator new_begin = begin_ + count;
            destroy_range(begin_, new_begin);
            deallocate_nodes(new_begin.node, begin_.node);
            begin_ = new_begin;
        } else {
            stl::copy(last, end_, first);
            iterator new_end = end_ - count;
            destroy_range(new_end, end_);
            deallocate_nodes(new_end.node + 1, end_.node + 1);
            end_ = new_end;
        }
        return begin_ + before;
    }

    void clear() {
        for (pointer* node = begin_.node + 1; node < end_.node; ++node) {
            destroy_block(*node, *node + block_size);
            deallocate_block(*node);
        }
        if (begin_.node != end_.node) {
            destroy_block(begin_.current, begin_.last);
            destroy_block(end_.first, end_.current);
            deallocate_block(end_.first);
        } else {
            destroy_block(begin_.current, end_.current);
        }
        end_ = begin_;
    }
    void resize(size_type count, const T& value = T()) {
        if (count < size())
            erase(begin_ + count, end_);
        else
            insert(end_, count - size(), value);
    }
    void assign(size_type count, const T& value) {
        size_type old_size = size();
        if (count > old_size) {
            stl::fill(begin_, end_, value);
            insert(end_, count - old_size, value);
        } else {
            iterator finish = begin_ + count;
            stl::fill(begin_, finish, value);
            erase(finish, end_);
        }
    }
    template<class InputIterator>
    typename enable_if<!is_integral<InputIterator>::value>::type assign(InputIterator first, InputIterator last) {
        clear();
        for (; first != last; ++first)
            push_back(*first);
    }
    void swap(deque& other) {
        stl::swap(begin_, other.begin_);
        stl::swap(end_, other.end_);
        stl::swap(map_, other.map_);
        stl::swap(map_size_, other.map_size_);
    }

    void initialize_map(size_type count) {
        size_type nodes = count / block_size + 1;
        map_size_ = nodes + 2 > initial_map_size ? nodes + 2 : initial_map_size;
        map_ = static_cast<pointer*>(allocate_bytes(map_size_ * sizeof(pointer)));
        pointer* first_node = map_ + (map_size_ - nodes) / 2;
        pointer* last_node = first_node + nodes;
        for (pointer* slot = first_node; slot < last_node; ++slot)
            *slot = allocate_block();
        begin_.set_node(first_node);
        end_.set_node(last_node - 1);
        begin_.current = begin_.first;
        end_.current = end_.first + count % block_size;
    }

    void initialize_storage(size_type count) {
        begin_ = iterator();
        end_ = iterator();
        map_ = 0;
        map_size_ = 0;
        initialize_map(count);
    }

    void reallocate_map(size_type nodes_to_add, bool at_front) {
        difference_type old_count = end_.node - begin_.node + 1;
        size_type new_count = old_count + nodes_to_add;
        pointer* new_begin;
        if (map_size_ > new_count * 2) {
            new_begin = map_ + (map_size_ - new_count) / 2 + (at_front ? nodes_to_add : 0);
            if (address_value(new_begin) < address_value(begin_.node)) {
                byte_move(new_begin, begin_.node, byte_distance(begin_.node, end_.node) + sizeof(pointer));
            } else {
                difference_type bytes = static_cast<difference_type>(byte_distance(begin_.node, end_.node) + sizeof(pointer));
                if (bytes > 0) {
                    unsigned char* destination_end = static_cast<unsigned char*>(static_cast<void*>(new_begin + old_count));
                    byte_move(destination_end - bytes, begin_.node, bytes);
                }
            }
        } else {
            size_type new_map_size = map_size_ + (map_size_ < nodes_to_add ? nodes_to_add : map_size_) + 2;
            pointer* new_map = new_map_size ? static_cast<pointer*>(allocate_bytes(new_map_size * sizeof(pointer))) : 0;
            new_begin = new_map + (new_map_size - new_count) / 2 + (at_front ? nodes_to_add : 0);
            byte_move(new_begin, begin_.node, byte_distance(begin_.node, end_.node) + sizeof(pointer));
            deallocate_bytes(map_, map_size_ * sizeof(pointer));
            map_ = new_map;
            map_size_ = new_map_size;
        }
        begin_.set_node(new_begin);
        end_.set_node(new_begin + old_count - 1);
    }

private:
    enum { initial_map_size = 8, block_size = iterator::block_size, block_bytes = block_size * sizeof(T) };
    iterator begin_;
    iterator end_;
    pointer* map_;
    size_type map_size_;

    static pointer allocate_block() { return static_cast<pointer>(allocate_bytes(block_bytes)); }
    static void deallocate_block(pointer block) { deallocate_bytes(block, block_bytes); }
    static void deallocate_nodes(pointer* first, pointer* last) {
        for (; first < last; ++first)
            deallocate_block(*first);
    }
    static void destroy_block(pointer first, pointer last) {
        if (!is_plain<T>::value)
            for (; first != last; ++first)
                destroy(first);
    }
    static void destroy_range(iterator first, iterator last) {
        if (!is_plain<T>::value)
            for (; first != last; ++first)
                destroy(first.current);
    }
    static iterator uninitialized_copy_range(iterator first, iterator last, iterator destination) {
        for (; first != last; ++first, ++destination)
            construct(destination.current, *first);
        return destination;
    }
    static void uninitialized_fill_range(iterator first, iterator last, const T& value) {
        for (; first != last; ++first)
            construct(first.current, value);
    }
    void reserve_map_back(size_type nodes) {
        if (nodes + 1 > map_size_ - static_cast<size_type>(end_.node - map_))
            reallocate_map(nodes, false);
    }
    void reserve_map_front(size_type nodes) {
        if (nodes > static_cast<size_type>(begin_.node - map_))
            reallocate_map(nodes, true);
    }
    iterator reserve_elements_front(size_type count) {
        size_type vacancies = static_cast<size_type>(begin_.current - begin_.first);
        if (count > vacancies) {
            size_type nodes = (count - vacancies + block_size - 1) / block_size;
            reserve_map_front(nodes);
            for (size_type i = 1; i <= nodes; ++i)
                begin_.node[-static_cast<difference_type>(i)] = allocate_block();
        }
        return begin_ - count;
    }
    iterator reserve_elements_back(size_type count) {
        size_type vacancies = static_cast<size_type>(end_.last - end_.current - 1);
        if (count > vacancies) {
            size_type nodes = (count - vacancies + block_size - 1) / block_size;
            reserve_map_back(nodes);
            for (size_type i = 1; i <= nodes; ++i)
                end_.node[i] = allocate_block();
        }
        return end_ + count;
    }
    iterator insert_aux(iterator position, const T& value) {
        T saved(value);
        position = insert_aux_prepare(position);
        *position = saved;
        return position;
    }
    iterator insert_aux_prepare(iterator position) {
        difference_type index = position - begin_;
        if (index < static_cast<difference_type>(size() / 2)) {
            push_front(front());
            iterator front1 = begin_;
            ++front1;
            iterator front2 = front1;
            ++front2;
            position = begin_ + index;
            iterator position1 = position;
            ++position1;
            stl::copy(front2, position1, front1);
        } else {
            push_back(back());
            iterator back1 = end_;
            --back1;
            iterator back2 = back1;
            --back2;
            position = begin_ + index;
            stl::copy_backward(position, back2, back1);
        }
        return position;
    }
    void fill_insert(iterator position, size_type count, const T& value) {
        if (position.current == begin_.current) {
            iterator new_begin = reserve_elements_front(count);
            uninitialized_fill_range(new_begin, begin_, value);
            begin_ = new_begin;
        } else if (position.current == end_.current) {
            iterator new_end = reserve_elements_back(count);
            uninitialized_fill_range(end_, new_end, value);
            end_ = new_end;
        } else {
            insert_aux(position, count, value);
        }
    }
    void insert_aux(iterator position, size_type count, const T& value) {
        const difference_type before = position - begin_;
        size_type length = size();
        T saved(value);
        if (before < static_cast<difference_type>(length / 2)) {
            iterator new_begin = reserve_elements_front(count);
            iterator old_begin = begin_;
            position = begin_ + before;
            if (before >= static_cast<difference_type>(count)) {
                iterator begin_count = begin_ + static_cast<difference_type>(count);
                uninitialized_copy_range(begin_, begin_count, new_begin);
                begin_ = new_begin;
                stl::copy(begin_count, position, old_begin);
                stl::fill(position - static_cast<difference_type>(count), position, saved);
            } else {
                iterator middle = uninitialized_copy_range(begin_, position, new_begin);
                uninitialized_fill_range(middle, begin_, saved);
                begin_ = new_begin;
                stl::fill(old_begin, position, saved);
            }
        } else {
            iterator new_end = reserve_elements_back(count);
            iterator old_end = end_;
            const difference_type after = static_cast<difference_type>(length) - before;
            position = end_ - after;
            if (after > static_cast<difference_type>(count)) {
                iterator end_count = end_ - static_cast<difference_type>(count);
                uninitialized_copy_range(end_count, end_, end_);
                end_ = new_end;
                stl::copy_backward(position, end_count, old_end);
                stl::fill(position, position + static_cast<difference_type>(count), saved);
            } else {
                iterator middle = position + static_cast<difference_type>(count);
                uninitialized_fill_range(end_, middle, saved);
                uninitialized_copy_range(position, end_, middle);
                end_ = new_end;
                stl::fill(position, old_end, saved);
            }
        }
    }
    template<class InputIterator>
    static iterator uninitialized_copy_any(InputIterator first, InputIterator last, iterator destination) {
        for (; first != last; ++first, ++destination)
            construct(destination.current, *first);
        return destination;
    }
    template<class InputIterator>
    void range_insert(iterator position, InputIterator first, InputIterator last, input_iterator_tag) {
        difference_type index = position - begin_;
        for (; first != last; ++first, ++index)
            insert(begin_ + index, *first);
    }
    template<class ForwardIterator>
    void range_insert(iterator position, ForwardIterator first, ForwardIterator last, random_access_iterator_tag) {
        size_type count = static_cast<size_type>(stl::distance(first, last));
        if (position.current == begin_.current) {
            iterator new_begin = reserve_elements_front(count);
            uninitialized_copy_any(first, last, new_begin);
            begin_ = new_begin;
        } else if (position.current == end_.current) {
            iterator new_end = reserve_elements_back(count);
            uninitialized_copy_any(first, last, end_);
            end_ = new_end;
        } else {
            range_insert_aux(position, first, last, count);
        }
    }
    template<class ForwardIterator>
    void range_insert_aux(iterator position, ForwardIterator first, ForwardIterator last, size_type count) {
        const difference_type before = position - begin_;
        size_type length = size();
        if (before < static_cast<difference_type>(length / 2)) {
            iterator new_begin = reserve_elements_front(count);
            iterator old_begin = begin_;
            position = begin_ + before;
            if (before >= static_cast<difference_type>(count)) {
                iterator begin_count = begin_ + static_cast<difference_type>(count);
                uninitialized_copy_range(begin_, begin_count, new_begin);
                begin_ = new_begin;
                stl::copy(begin_count, position, old_begin);
                stl::copy(first, last, position - static_cast<difference_type>(count));
            } else {
                ForwardIterator middle = first;
                stl::advance(middle, static_cast<difference_type>(count) - before);
                iterator copied = uninitialized_copy_range(begin_, position, new_begin);
                uninitialized_copy_any(first, middle, copied);
                begin_ = new_begin;
                stl::copy(middle, last, old_begin);
            }
        } else {
            iterator new_end = reserve_elements_back(count);
            iterator old_end = end_;
            const difference_type after = static_cast<difference_type>(length) - before;
            position = end_ - after;
            if (after > static_cast<difference_type>(count)) {
                iterator end_count = end_ - static_cast<difference_type>(count);
                uninitialized_copy_range(end_count, end_, end_);
                end_ = new_end;
                stl::copy_backward(position, end_count, old_end);
                stl::copy(first, last, position);
            } else {
                ForwardIterator middle = first;
                stl::advance(middle, after);
                iterator copied = uninitialized_copy_any(middle, last, end_);
                uninitialized_copy_range(position, end_, copied);
                end_ = new_end;
                stl::copy(first, middle, position);
            }
        }
    }
    void push_back_aux(const T& value) {
        T saved(value);
        reserve_map_back(1);
        end_.node[1] = allocate_block();
        construct(end_.current, saved);
        end_.set_node(end_.node + 1);
        end_.current = end_.first;
    }
    void push_front_aux(const T& value) {
        T saved(value);
        reserve_map_front(1);
        begin_.node[-1] = allocate_block();
        begin_.set_node(begin_.node - 1);
        begin_.current = begin_.last - 1;
        construct(begin_.current, saved);
    }
};

template<class T, class A>
inline bool operator==(const deque<T, A>& left, const deque<T, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class T, class A>
inline bool operator!=(const deque<T, A>& left, const deque<T, A>& right) { return !(left == right); }
template<class T, class A>
inline bool operator<(const deque<T, A>& left, const deque<T, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class T, class A>
inline bool operator>(const deque<T, A>& left, const deque<T, A>& right) { return right < left; }
template<class T, class A>
inline bool operator<=(const deque<T, A>& left, const deque<T, A>& right) { return !(right < left); }
template<class T, class A>
inline bool operator>=(const deque<T, A>& left, const deque<T, A>& right) { return !(left < right); }
template<class T, class A>
inline void swap(deque<T, A>& left, deque<T, A>& right) { left.swap(right); }

}
