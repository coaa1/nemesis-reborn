#pragma once

#include "memory.h"
#include "string.h"

namespace stl {

enum { hashtable_default_bucket_hint = 100 };

template<class Key>
struct hash {
    size_t operator()(const Key& key) const { return static_cast<size_t>(key); }
};

template<class T>
struct hash<T*> {
    size_t operator()(T* key) const { return pointer_value(key); }
};

inline size_t hash_character_range(const char* first, const char* last) {
    const size_t multiplier = 5;
    const size_t count = byte_distance(first, last);
    size_t result = 0;
    for (size_t i = 0; i < count; ++i)
        result = result * multiplier + static_cast<int>(static_cast<signed char>(first[i]));
    return result;
}

template<>
struct hash<string> {
    size_t operator()(const string& key) const { return hash_character_range(key.begin(), key.end()); }
};

template<>
struct hash<const char*> {
    size_t operator()(const char* key) const {
        const char* end = key;
        while (*end)
            ++end;
        return hash_character_range(key, end);
    }
};

template<>
struct hash<char*> : hash<const char*> {};

inline size_t hashtable_next_prime(size_t minimum) {
    static const size_t primes[] = {
        53u, 97u, 193u, 389u, 769u, 1543u, 3079u, 6151u, 12289u, 24593u, 49157u, 98317u, 196613u, 393241u,
        786433u, 1572869u, 3145739u, 6291469u, 12582917u, 25165843u, 50331653u, 100663319u, 201326611u,
        402653189u, 805306457u, 1610612741u, 3221225473u, 4294967291u
    };
    const size_t prime_count = sizeof(primes) / sizeof(primes[0]);
    const size_t* first = primes;
    size_t count = prime_count;
    while (count != 0) {
        size_t half = count / 2;
        if (first[half] < minimum) {
            first += half + 1;
            count -= half + 1;
        } else {
            count = half;
        }
    }
    size_t index = size_t(first - primes);
    return primes[index < prime_count ? index : prime_count - 1];
}

#pragma pack(push, 2)
template<class Value>
struct hashtable_node {
    hashtable_node* next_;
    Value value_;
};
#pragma pack(pop)

template<class Value, class Table, class Reference = Value&, class Pointer = Value*>
struct hashtable_iterator {
    typedef forward_iterator_tag iterator_category;
    typedef Value value_type;
    typedef ptrdiff_t difference_type;
    typedef Reference reference;
    typedef Pointer pointer;
    typedef hashtable_node<Value> node_type;
    node_type* node_;
    const Table* table_;

    hashtable_iterator() : node_(0), table_(0) {}
    hashtable_iterator(node_type* node, const Table* table) : node_(node), table_(table) {}
    hashtable_iterator(const hashtable_iterator<Value, Table, Value&, Value*>& other)
        : node_(other.node_), table_(other.table_) {}
    reference operator*() const { return node_->value_; }
    pointer operator->() const { return &node_->value_; }
    hashtable_iterator& operator++() {
        node_type* old = node_;
        node_ = node_->next_;
        if (!node_)
            node_ = table_->next_bucket(old);
        return *this;
    }
    hashtable_iterator operator++(int) { hashtable_iterator old(*this); ++*this; return old; }
};

template<class V, class T, class R1, class P1, class R2, class P2>
inline bool operator==(const hashtable_iterator<V, T, R1, P1>& left, const hashtable_iterator<V, T, R2, P2>& right) {
    return left.node_ == right.node_;
}

template<class V, class T, class R1, class P1, class R2, class P2>
inline bool operator!=(const hashtable_iterator<V, T, R1, P1>& left, const hashtable_iterator<V, T, R2, P2>& right) {
    return left.node_ != right.node_;
}

#pragma pack(push, 2)
template<class Value, class Key, class Hash, class ExtractKey, class EqualKey, class Alloc = allocator<Value> >
class hashtable {
    typedef hashtable_node<Value> node_type;
    Hash hash_;
    EqualKey equal_;
    ExtractKey extract_;
    node_type** buckets_;
    node_type** buckets_end_;
    node_type** buckets_capacity_;
    size_t size_;

    // Preserve the representation of empty functors as well as stateful POD functors.
    template<class Functor>
    static void preserve_functor_bytes(Functor& destination, const Functor& source) {
        if (is_plain<Functor>::value)
            byte_move(&destination, &source, sizeof(Functor));
    }

    template<class Functor>
    static void swap_functors(Functor& left, Functor& right) {
        if (is_plain<Functor>::value) {
            unsigned char saved[sizeof(Functor)];
            byte_move(saved, &left, sizeof(Functor));
            byte_move(&left, &right, sizeof(Functor));
            byte_move(&right, saved, sizeof(Functor));
        } else {
            Functor saved = left;
            left = right;
            right = saved;
        }
    }

    size_t bucket_for(const Key& key, size_t count) const { return hash_(key) % count; }
    size_t bucket_for_value(const Value& value, size_t count) const { return bucket_for(extract_(value), count); }

    static node_type** allocate_buckets(size_t count) {
        node_type** buckets = static_cast<node_type**>(allocate_bytes(count * sizeof(node_type*)));
        for (size_t i = 0; i != count; ++i)
            buckets[i] = 0;
        return buckets;
    }

    void initialize_buckets(size_t requested) {
        size_t count = hashtable_next_prime(requested);
        buckets_ = allocate_buckets(count);
        buckets_end_ = buckets_ + count;
        buckets_capacity_ = buckets_end_;
        size_ = 0;
    }

    static node_type* create_node(const Value& value) {
        node_type* node = static_cast<node_type*>(allocate_bytes(sizeof(node_type)));
        node->next_ = 0;
        stl::construct(&node->value_, value);
        return node;
    }

    static void release_node(node_type* node) {
        stl::destroy(&node->value_);
        deallocate_bytes(node, sizeof(node_type));
    }

    void copy_buckets(const hashtable& source) {
        size_t count = source.bucket_count();
        buckets_ = allocate_buckets(count);
        buckets_end_ = buckets_ + count;
        buckets_capacity_ = buckets_end_;
        for (size_t i = 0; i != count; ++i) {
            node_type** output = buckets_ + i;
            for (node_type* input = source.buckets_[i]; input; input = input->next_) {
                *output = create_node(input->value_);
                output = &(*output)->next_;
            }
        }
        size_ = source.size_;
    }

public:
    typedef Value value_type;
    typedef Key key_type;
    typedef Hash hasher;
    typedef EqualKey key_equal;
    typedef Alloc allocator_type;
    typedef size_t size_type;
    typedef ptrdiff_t difference_type;
    typedef Value& reference;
    typedef const Value& const_reference;
    typedef Value* pointer;
    typedef const Value* const_pointer;
    typedef hashtable_iterator<Value, hashtable> iterator;
    typedef hashtable_iterator<Value, hashtable, const Value&, const Value*> const_iterator;

    hashtable() { initialize_buckets(hashtable_default_bucket_hint); }
    explicit hashtable(size_t requested, const Hash& hash = Hash(), const EqualKey& equal = EqualKey(),
                       const ExtractKey& extract = ExtractKey(), const Alloc& = Alloc())
        : hash_(hash), equal_(equal), extract_(extract) {
        preserve_functor_bytes(hash_, hash);
        preserve_functor_bytes(equal_, equal);
        preserve_functor_bytes(extract_, extract);
        initialize_buckets(requested);
    }
    hashtable(const hashtable& source) : hash_(source.hash_), equal_(source.equal_), extract_(source.extract_) {
        preserve_functor_bytes(hash_, source.hash_);
        preserve_functor_bytes(equal_, source.equal_);
        preserve_functor_bytes(extract_, source.extract_);
        copy_buckets(source);
    }
    ~hashtable() {
        clear();
        deallocate_bytes(buckets_, size_t(buckets_capacity_ - buckets_) * sizeof(node_type*));
    }
    hashtable& operator=(const hashtable& source) {
        if (this != &source) {
            clear();
            deallocate_bytes(buckets_, size_t(buckets_capacity_ - buckets_) * sizeof(node_type*));
            hash_ = source.hash_;
            equal_ = source.equal_;
            extract_ = source.extract_;
            preserve_functor_bytes(hash_, source.hash_);
            preserve_functor_bytes(equal_, source.equal_);
            preserve_functor_bytes(extract_, source.extract_);
            copy_buckets(source);
        }
        return *this;
    }

    allocator_type get_allocator() const { return allocator_type(); }
    hasher hash_funct() const { return hash_; }
    key_equal key_eq() const { return equal_; }
    bool empty() const { return size_ == 0; }
    size_type size() const { return size_; }
    size_type max_size() const { return size_type(-1) / sizeof(node_type); }
    size_type bucket_count() const { return size_type(buckets_end_ - buckets_); }
    size_type max_bucket_count() const { return hashtable_next_prime(size_type(-1)); }
    size_type elems_in_bucket(size_type bucket) const {
        size_type count = 0;
        for (node_type* node = buckets_[bucket]; node; node = node->next_)
            ++count;
        return count;
    }

    iterator begin() {
        for (size_type i = 0; i < bucket_count(); ++i)
            if (buckets_[i])
                return iterator(buckets_[i], this);
        return end();
    }
    const_iterator begin() const {
        for (size_type i = 0; i < bucket_count(); ++i)
            if (buckets_[i])
                return const_iterator(buckets_[i], this);
        return end();
    }
    iterator end() { return iterator(0, this); }
    const_iterator end() const { return const_iterator(0, this); }
    node_type* next_bucket(node_type* current) const {
        size_type bucket = bucket_for_value(current->value_, bucket_count());
        while (++bucket < bucket_count())
            if (buckets_[bucket])
                return buckets_[bucket];
        return 0;
    }

    iterator find(const Key& key) {
        node_type* node = buckets_[bucket_for(key, bucket_count())];
        while (node && !equal_(extract_(node->value_), key))
            node = node->next_;
        return iterator(node, this);
    }
    const_iterator find(const Key& key) const {
        node_type* node = buckets_[bucket_for(key, bucket_count())];
        while (node && !equal_(extract_(node->value_), key))
            node = node->next_;
        return const_iterator(node, this);
    }
    size_type count(const Key& key) const {
        size_type count = 0;
        for (node_type* node = buckets_[bucket_for(key, bucket_count())]; node; node = node->next_)
            if (equal_(extract_(node->value_), key))
                ++count;
        return count;
    }
    pair<iterator, iterator> equal_range(const Key& key) {
        iterator first = find(key);
        if (first == end())
            return pair<iterator, iterator>(first, first);
        iterator last = first;
        do { ++last; } while (last != end() && equal_(extract_(*last), key));
        return pair<iterator, iterator>(first, last);
    }
    pair<const_iterator, const_iterator> equal_range(const Key& key) const {
        pair<iterator, iterator> range = const_cast<hashtable*>(this)->equal_range(key);
        return pair<const_iterator, const_iterator>(range.first, range.second);
    }

    pair<iterator, bool> insert_unique_noresize(const Value& value) {
        size_type bucket = bucket_for_value(value, bucket_count());
        node_type* first = buckets_[bucket];
        for (node_type* node = first; node; node = node->next_)
            if (equal_(extract_(node->value_), extract_(value)))
                return pair<iterator, bool>(iterator(node, this), false);
        node_type* node = create_node(value);
        node->next_ = first;
        buckets_[bucket] = node;
        ++size_;
        return pair<iterator, bool>(iterator(node, this), true);
    }
    pair<iterator, bool> insert_unique(const Value& value) {
        resize(size_ + 1);
        return insert_unique_noresize(value);
    }
    iterator insert_equal_noresize(const Value& value) {
        size_type bucket = bucket_for_value(value, bucket_count());
        node_type* first = buckets_[bucket];
        for (node_type* current = first; current; current = current->next_) {
            if (equal_(extract_(current->value_), extract_(value))) {
                node_type* node = create_node(value);
                node->next_ = current->next_;
                current->next_ = node;
                ++size_;
                return iterator(node, this);
            }
        }
        node_type* node = create_node(value);
        node->next_ = first;
        buckets_[bucket] = node;
        ++size_;
        return iterator(node, this);
    }
    iterator insert_equal(const Value& value) {
        resize(size_ + 1);
        return insert_equal_noresize(value);
    }
    reference find_or_insert(const Value& value) {
        iterator found = find(extract_(value));
        return found == end() ? *insert_unique(value).first : *found;
    }
    template<class InputIterator>
    void insert_unique(InputIterator first, InputIterator last) {
        for (; first != last; ++first)
            insert_unique(*first);
    }
    template<class InputIterator>
    void insert_equal(InputIterator first, InputIterator last) {
        for (; first != last; ++first)
            insert_equal(*first);
    }

    void resize(size_type requested) {
        size_type old_count = bucket_count();
        if (requested <= old_count)
            return;
        size_type count = hashtable_next_prime(requested);
        if (count <= old_count)
            return;
        node_type** replacement = allocate_buckets(count);
        for (size_type i = 0; i != old_count; ++i) {
            while (node_type* node = buckets_[i]) {
                size_type bucket = bucket_for_value(node->value_, count);
                buckets_[i] = node->next_;
                node->next_ = replacement[bucket];
                replacement[bucket] = node;
            }
        }
        node_type** old_buckets = buckets_;
        size_type old_capacity = size_type(buckets_capacity_ - buckets_);
        buckets_ = replacement;
        buckets_end_ = replacement + count;
        buckets_capacity_ = buckets_end_;
        deallocate_bytes(old_buckets, old_capacity * sizeof(node_type*));
    }

    size_type erase(const Key& key) {
        size_type bucket = bucket_for(key, bucket_count());
        size_type removed = 0;
        node_type* first = buckets_[bucket];
        if (!first)
            return removed;
        node_type* previous = first;
        node_type* node = first->next_;
        while (node) {
            if (equal_(extract_(node->value_), key)) {
                previous->next_ = node->next_;
                release_node(node);
                node = previous->next_;
                ++removed;
                --size_;
            } else {
                previous = node;
                node = node->next_;
            }
        }
        if (equal_(extract_(first->value_), key)) {
            buckets_[bucket] = first->next_;
            release_node(first);
            ++removed;
            --size_;
        }
        return removed;
    }
    void erase(iterator position) {
        if (!position.node_)
            return;
        size_type bucket = bucket_for_value(*position, bucket_count());
        node_type** link = &buckets_[bucket];
        while (*link != position.node_)
            link = &(*link)->next_;
        *link = position.node_->next_;
        release_node(position.node_);
        --size_;
    }
    void erase(iterator first, iterator last) {
        while (first != last)
            erase(first++);
    }
    void clear() {
        for (size_type i = 0; i < bucket_count(); ++i) {
            node_type* node = buckets_[i];
            while (node) {
                node_type* next = node->next_;
                release_node(node);
                node = next;
            }
            buckets_[i] = 0;
        }
        size_ = 0;
    }

    void swap(hashtable& other) {
        swap_functors(hash_, other.hash_);
        swap_functors(equal_, other.equal_);
        swap_functors(extract_, other.extract_);
        node_type** buckets = buckets_; buckets_ = other.buckets_; other.buckets_ = buckets;
        buckets = buckets_end_; buckets_end_ = other.buckets_end_; other.buckets_end_ = buckets;
        buckets = buckets_capacity_; buckets_capacity_ = other.buckets_capacity_; other.buckets_capacity_ = buckets;
        size_type size = size_; size_ = other.size_; other.size_ = size;
    }
};
#pragma pack(pop)

} // namespace stl
