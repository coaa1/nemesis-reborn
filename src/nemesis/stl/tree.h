#pragma once

#include "memory.h"

namespace stl {

enum tree_color { tree_red = 0, tree_black = 1 };

// Two-byte alignment also applies to the links preceding a node's value.
#pragma pack(push, 2)
struct tree_node_base {
    unsigned char color_;
    unsigned char padding_;
    tree_node_base* parent_;
    tree_node_base* left_;
    tree_node_base* right_;

    static tree_node_base* minimum(tree_node_base* node) {
        while (node->left_)
            node = node->left_;
        return node;
    }

    static tree_node_base* maximum(tree_node_base* node) {
        while (node->right_)
            node = node->right_;
        return node;
    }
};

template<class Value>
struct tree_node : tree_node_base {
    Value value_;
};
#pragma pack(pop)

inline tree_node_base* tree_increment(tree_node_base* node) {
    if (node->right_)
        return tree_node_base::minimum(node->right_);
    tree_node_base* parent = node->parent_;
    while (node == parent->right_) {
        node = parent;
        parent = parent->parent_;
    }
    return node->right_ == parent ? node : parent;
}

inline tree_node_base* tree_decrement(tree_node_base* node) {
    if (node->color_ == tree_red && node->parent_->parent_ == node)
        return node->right_;
    if (node->left_)
        return tree_node_base::maximum(node->left_);
    tree_node_base* parent = node->parent_;
    while (node == parent->left_) {
        node = parent;
        parent = parent->parent_;
    }
    return parent;
}

inline void tree_rotate_left(tree_node_base* node, tree_node_base*& root) {
    tree_node_base* pivot = node->right_;
    node->right_ = pivot->left_;
    if (pivot->left_)
        pivot->left_->parent_ = node;
    pivot->parent_ = node->parent_;
    if (node == root)
        root = pivot;
    else if (node == node->parent_->left_)
        node->parent_->left_ = pivot;
    else
        node->parent_->right_ = pivot;
    pivot->left_ = node;
    node->parent_ = pivot;
}

inline void tree_rotate_right(tree_node_base* node, tree_node_base*& root) {
    tree_node_base* pivot = node->left_;
    node->left_ = pivot->right_;
    if (pivot->right_)
        pivot->right_->parent_ = node;
    pivot->parent_ = node->parent_;
    if (node == root)
        root = pivot;
    else if (node == node->parent_->right_)
        node->parent_->right_ = pivot;
    else
        node->parent_->left_ = pivot;
    pivot->right_ = node;
    node->parent_ = pivot;
}

inline void tree_rebalance_insert(tree_node_base* node, tree_node_base*& root) {
    node->color_ = tree_red;
    while (node != root && node->parent_->color_ == tree_red) {
        tree_node_base* parent = node->parent_;
        tree_node_base* grandparent = parent->parent_;
        if (parent == grandparent->left_) {
            tree_node_base* uncle = grandparent->right_;
            if (uncle && uncle->color_ == tree_red) {
                parent->color_ = tree_black;
                uncle->color_ = tree_black;
                grandparent->color_ = tree_red;
                node = grandparent;
            } else {
                if (node == parent->right_) {
                    node = parent;
                    tree_rotate_left(node, root);
                }
                node->parent_->color_ = tree_black;
                node->parent_->parent_->color_ = tree_red;
                tree_rotate_right(node->parent_->parent_, root);
            }
        } else {
            tree_node_base* uncle = grandparent->left_;
            if (uncle && uncle->color_ == tree_red) {
                parent->color_ = tree_black;
                uncle->color_ = tree_black;
                grandparent->color_ = tree_red;
                node = grandparent;
            } else {
                if (node == parent->left_) {
                    node = parent;
                    tree_rotate_right(node, root);
                }
                node->parent_->color_ = tree_black;
                node->parent_->parent_->color_ = tree_red;
                tree_rotate_left(node->parent_->parent_, root);
            }
        }
    }
    root->color_ = tree_black;
}

inline tree_node_base* tree_rebalance_erase(
    tree_node_base* node, tree_node_base*& root, tree_node_base*& leftmost, tree_node_base*& rightmost) {
    tree_node_base* removed = node;
    tree_node_base* child;
    tree_node_base* child_parent;
    if (!removed->left_)
        child = removed->right_;
    else if (!removed->right_)
        child = removed->left_;
    else {
        removed = tree_node_base::minimum(removed->right_);
        child = removed->right_;
    }

    if (removed != node) {
        node->left_->parent_ = removed;
        removed->left_ = node->left_;
        if (removed != node->right_) {
            child_parent = removed->parent_;
            if (child)
                child->parent_ = removed->parent_;
            removed->parent_->left_ = child;
            removed->right_ = node->right_;
            node->right_->parent_ = removed;
        } else {
            child_parent = removed;
        }
        if (root == node)
            root = removed;
        else if (node->parent_->left_ == node)
            node->parent_->left_ = removed;
        else
            node->parent_->right_ = removed;
        removed->parent_ = node->parent_;
        unsigned char color = removed->color_;
        removed->color_ = node->color_;
        node->color_ = color;
        removed = node;
    } else {
        child_parent = removed->parent_;
        if (child)
            child->parent_ = removed->parent_;
        if (root == node)
            root = child;
        else if (node->parent_->left_ == node)
            node->parent_->left_ = child;
        else
            node->parent_->right_ = child;
        if (leftmost == node)
            leftmost = node->right_ ? tree_node_base::minimum(child) : node->parent_;
        if (rightmost == node)
            rightmost = node->left_ ? tree_node_base::maximum(child) : node->parent_;
    }

    if (removed->color_ != tree_red) {
        while (child != root && (!child || child->color_ == tree_black)) {
            if (child == child_parent->left_) {
                tree_node_base* sibling = child_parent->right_;
                if (sibling->color_ == tree_red) {
                    sibling->color_ = tree_black;
                    child_parent->color_ = tree_red;
                    tree_rotate_left(child_parent, root);
                    sibling = child_parent->right_;
                }
                if ((!sibling->left_ || sibling->left_->color_ == tree_black) &&
                    (!sibling->right_ || sibling->right_->color_ == tree_black)) {
                    sibling->color_ = tree_red;
                    child = child_parent;
                    child_parent = child_parent->parent_;
                } else {
                    if (!sibling->right_ || sibling->right_->color_ == tree_black) {
                        if (sibling->left_)
                            sibling->left_->color_ = tree_black;
                        sibling->color_ = tree_red;
                        tree_rotate_right(sibling, root);
                        sibling = child_parent->right_;
                    }
                    sibling->color_ = child_parent->color_;
                    child_parent->color_ = tree_black;
                    if (sibling->right_)
                        sibling->right_->color_ = tree_black;
                    tree_rotate_left(child_parent, root);
                    break;
                }
            } else {
                tree_node_base* sibling = child_parent->left_;
                if (sibling->color_ == tree_red) {
                    sibling->color_ = tree_black;
                    child_parent->color_ = tree_red;
                    tree_rotate_right(child_parent, root);
                    sibling = child_parent->left_;
                }
                if ((!sibling->right_ || sibling->right_->color_ == tree_black) &&
                    (!sibling->left_ || sibling->left_->color_ == tree_black)) {
                    sibling->color_ = tree_red;
                    child = child_parent;
                    child_parent = child_parent->parent_;
                } else {
                    if (!sibling->left_ || sibling->left_->color_ == tree_black) {
                        if (sibling->right_)
                            sibling->right_->color_ = tree_black;
                        sibling->color_ = tree_red;
                        tree_rotate_left(sibling, root);
                        sibling = child_parent->left_;
                    }
                    sibling->color_ = child_parent->color_;
                    child_parent->color_ = tree_black;
                    if (sibling->left_)
                        sibling->left_->color_ = tree_black;
                    tree_rotate_right(child_parent, root);
                    break;
                }
            }
        }
        if (child)
            child->color_ = tree_black;
    }
    return removed;
}

template<class Value, class Reference = Value&, class Pointer = Value*>
struct tree_iterator {
    typedef bidirectional_iterator_tag iterator_category;
    typedef Value value_type;
    typedef ptrdiff_t difference_type;
    typedef Reference reference;
    typedef Pointer pointer;
    tree_node_base* node_;

    tree_iterator() : node_(0) {}
    explicit tree_iterator(tree_node_base* node) : node_(node) {}
    tree_iterator(const tree_iterator<Value, Value&, Value*>& other) : node_(other.node_) {}
    reference operator*() const { return static_cast<tree_node<Value>*>(node_)->value_; }
    pointer operator->() const { return &operator*(); }
    tree_iterator& operator++() { node_ = tree_increment(node_); return *this; }
    tree_iterator operator++(int) { tree_iterator old(*this); ++*this; return old; }
    tree_iterator& operator--() { node_ = tree_decrement(node_); return *this; }
    tree_iterator operator--(int) { tree_iterator old(*this); --*this; return old; }
};

template<class V, class R1, class P1, class R2, class P2>
inline bool operator==(const tree_iterator<V, R1, P1>& left, const tree_iterator<V, R2, P2>& right) {
    return left.node_ == right.node_;
}

template<class V, class R1, class P1, class R2, class P2>
inline bool operator!=(const tree_iterator<V, R1, P1>& left, const tree_iterator<V, R2, P2>& right) {
    return left.node_ != right.node_;
}

#pragma pack(push, 2)
template<class Key, class Value, class KeyOfValue, class Compare = less<Key>, class Alloc = allocator<Value> >
class tree {
    typedef tree_node<Value> node_type;
    tree_node_base* header_;
    size_t size_;
    Compare compare_;

    tree_node_base*& root() { return header_->parent_; }
    tree_node_base* root() const { return header_->parent_; }
    static const Key& key(tree_node_base* node) { return KeyOfValue()(static_cast<node_type*>(node)->value_); }

    // Stateless comparators still occupy a byte in the container's representation.
    void preserve_compare_bytes(const Compare& source) {
        if (is_plain<Compare>::value)
            byte_move(&compare_, &source, sizeof(Compare));
    }

    void allocate_header() {
        header_ = 0;
        header_ = static_cast<node_type*>(allocate_bytes(sizeof(node_type)));
        size_ = 0;
    }

    void initialize() {
        allocate_header();
        header_->color_ = tree_red;
        root() = 0;
        header_->left_ = header_;
        header_->right_ = header_;
    }

    static node_type* create_node(const Value& value) {
        node_type* node = static_cast<node_type*>(allocate_bytes(sizeof(node_type)));
        stl::construct(&node->value_, value);
        return node;
    }

    static void release_node(tree_node_base* node) {
        stl::destroy(&static_cast<node_type*>(node)->value_);
        deallocate_bytes(node, sizeof(node_type));
    }

    static void erase_subtree(tree_node_base* node) {
        while (node) {
            erase_subtree(node->right_);
            tree_node_base* next = node->left_;
            release_node(node);
            node = next;
        }
    }

    static tree_node_base* clone_subtree(tree_node_base* source, tree_node_base* parent) {
        node_type* top = create_node(static_cast<node_type*>(source)->value_);
        top->color_ = source->color_;
        top->left_ = 0;
        top->right_ = 0;
        top->parent_ = parent;
        if (source->right_)
            top->right_ = clone_subtree(source->right_, top);
        tree_node_base* tail = top;
        for (source = source->left_; source; source = source->left_) {
            node_type* node = create_node(static_cast<node_type*>(source)->value_);
            node->color_ = source->color_;
            node->left_ = 0;
            node->right_ = 0;
            tail->left_ = node;
            node->parent_ = tail;
            if (source->right_)
                node->right_ = clone_subtree(source->right_, node);
            tail = node;
        }
        return top;
    }

public:
    typedef Key key_type;
    typedef Value value_type;
    typedef Compare key_compare;
    typedef Alloc allocator_type;
    typedef size_t size_type;
    typedef ptrdiff_t difference_type;
    typedef Value& reference;
    typedef const Value& const_reference;
    typedef Value* pointer;
    typedef const Value* const_pointer;
    typedef tree_iterator<Value> iterator;
    typedef tree_iterator<Value, const Value&, const Value*> const_iterator;
    typedef stl::reverse_iterator<iterator> reverse_iterator;
    typedef stl::reverse_iterator<const_iterator> const_reverse_iterator;

    tree() { initialize(); }
    explicit tree(const Compare& compare, const Alloc& = Alloc()) : compare_(compare) {
        allocate_header();
        preserve_compare_bytes(compare);
        header_->color_ = tree_red;
        root() = 0;
        header_->left_ = header_;
        header_->right_ = header_;
    }
    tree(const tree& other) : compare_(other.compare_) {
        allocate_header();
        preserve_compare_bytes(other.compare_);
        if (other.root()) {
            header_->color_ = tree_red;
            tree_node_base* copiedRoot = clone_subtree(other.root(), header_);
            root() = copiedRoot;
            header_->left_ = tree_node_base::minimum(root());
            header_->right_ = tree_node_base::maximum(root());
        } else {
            header_->color_ = tree_red;
            root() = 0;
            header_->left_ = header_;
            header_->right_ = header_;
        }
        size_ = other.size_;
    }
    ~tree() { clear(); deallocate_bytes(header_, sizeof(node_type)); }
    tree& operator=(const tree& other) {
        if (this != &other) {
            clear();
            size_ = 0;
            compare_ = other.compare_;
            preserve_compare_bytes(other.compare_);
            if (other.root()) {
                root() = clone_subtree(other.root(), header_);
                header_->left_ = tree_node_base::minimum(root());
                header_->right_ = tree_node_base::maximum(root());
                size_ = other.size_;
            } else {
                root() = 0;
                header_->left_ = header_;
                header_->right_ = header_;
            }
        }
        return *this;
    }

    allocator_type get_allocator() const { return allocator_type(); }
    key_compare key_comp() const { return compare_; }
    iterator begin() { return iterator(header_->left_); }
    const_iterator begin() const { return const_iterator(header_->left_); }
    iterator end() { return iterator(header_); }
    const_iterator end() const { return const_iterator(header_); }
    reverse_iterator rbegin() { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
    reverse_iterator rend() { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }
    bool empty() const { return size_ == 0; }
    size_type size() const { return size_; }
    size_type max_size() const { return size_type(-1) / sizeof(node_type); }

    iterator insert_node(tree_node_base* parent, const Value& value, bool left) {
        node_type* node = create_node(value);
        if (left) {
            parent->left_ = node;
            if (parent == header_) {
                root() = node;
                header_->right_ = node;
            } else if (parent == header_->left_) {
                header_->left_ = node;
            }
        } else {
            parent->right_ = node;
            if (parent == header_->right_)
                header_->right_ = node;
        }
        node->parent_ = parent;
        node->left_ = 0;
        node->right_ = 0;
        tree_rebalance_insert(node, root());
        ++size_;
        return iterator(node);
    }

    pair<iterator, bool> insert_unique(const Value& value) {
        tree_node_base* parent = header_;
        tree_node_base* current = root();
        bool left = true;
        while (current) {
            parent = current;
            left = compare_(KeyOfValue()(value), key(current));
            current = left ? current->left_ : current->right_;
        }
        iterator candidate(parent);
        if (left) {
            if (candidate == begin())
                return pair<iterator, bool>(insert_node(parent, value, true), true);
            --candidate;
        }
        if (compare_(key(candidate.node_), KeyOfValue()(value)))
            return pair<iterator, bool>(insert_node(parent, value, parent == header_ || left), true);
        return pair<iterator, bool>(candidate, false);
    }

    iterator insert_equal(const Value& value) {
        tree_node_base* parent = header_;
        tree_node_base* current = root();
        bool left = true;
        while (current) {
            parent = current;
            left = compare_(KeyOfValue()(value), key(current));
            current = left ? current->left_ : current->right_;
        }
        return insert_node(parent, value, left);
    }

    iterator insert_unique(iterator hint, const Value& value) {
        const Key& search = KeyOfValue()(value);
        if (hint == begin()) {
            if (empty())
                return insert_unique(value).first;
            if (compare_(search, key(hint.node_)))
                return insert_node(hint.node_, value, true);
            if (!compare_(key(hint.node_), search))
                return hint;
            iterator next(hint);
            ++next;
            if (next == end())
                return insert_node(hint.node_, value, hint.node_ == header_);
            if (compare_(search, key(next.node_)))
                return hint.node_->right_ ? insert_node(next.node_, value, true)
                                         : insert_node(hint.node_, value, hint.node_ == header_);
        } else if (hint == end()) {
            if (compare_(key(header_->right_), search))
                return insert_node(header_->right_, value, header_->right_ == header_);
        } else {
            iterator previous(hint);
            --previous;
            bool less = compare_(search, key(hint.node_));
            if (less && compare_(key(previous.node_), search))
                return previous.node_->right_ ? insert_node(hint.node_, value, true)
                                             : insert_node(previous.node_, value, previous.node_ == header_);
            iterator next(hint);
            ++next;
            if (!less) {
                if (!compare_(key(hint.node_), search))
                    return hint;
                if (next == end() || compare_(search, key(next.node_)))
                    return hint.node_->right_ ? insert_node(next.node_, value, true)
                                             : insert_node(hint.node_, value, hint.node_ == header_);
            }
        }
        return insert_unique(value).first;
    }

    iterator insert_equal(iterator hint, const Value& value) {
        const Key& search = KeyOfValue()(value);
        if (hint == begin()) {
            if (!empty() && !compare_(key(hint.node_), search))
                return insert_node(hint.node_, value, true);
        } else if (hint == end()) {
            if (!compare_(search, key(header_->right_)))
                return insert_node(header_->right_, value, false);
        } else {
            iterator previous(hint);
            --previous;
            if (!compare_(search, key(previous.node_)) && !compare_(key(hint.node_), search))
                return previous.node_->right_ ? insert_node(hint.node_, value, true)
                                             : insert_node(previous.node_, value, false);
        }
        return insert_equal(value);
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

    iterator lower_bound(const Key& search) {
        tree_node_base* candidate = header_;
        tree_node_base* current = root();
        while (current) {
            if (compare_(key(current), search)) {
                current = current->right_;
            } else {
                candidate = current;
                current = current->left_;
            }
        }
        return iterator(candidate);
    }
    const_iterator lower_bound(const Key& search) const {
        return const_iterator(const_cast<tree*>(this)->lower_bound(search));
    }
    iterator upper_bound(const Key& search) {
        tree_node_base* candidate = header_;
        tree_node_base* current = root();
        while (current) {
            if (compare_(search, key(current))) {
                candidate = current;
                current = current->left_;
            } else {
                current = current->right_;
            }
        }
        return iterator(candidate);
    }
    const_iterator upper_bound(const Key& search) const {
        return const_iterator(const_cast<tree*>(this)->upper_bound(search));
    }
    iterator find(const Key& search) {
        iterator candidate = lower_bound(search);
        return candidate == end() || compare_(search, key(candidate.node_)) ? end() : candidate;
    }
    const_iterator find(const Key& search) const { return const_iterator(const_cast<tree*>(this)->find(search)); }
    // Searches with a key of another type when the order says it accepts one: each comparison converts the key again, the
    // way the original's member template find did.
    template<class SearchKey, class Order = Compare, class = typename Order::is_transparent>
    iterator find(const SearchKey& search) {
        tree_node_base* candidate = header_;
        tree_node_base* current = root();
        while (current) {
            if (compare_(key(current), search)) {
                current = current->right_;
            } else {
                candidate = current;
                current = current->left_;
            }
        }
        return candidate == header_ || compare_(search, key(candidate)) ? end() : iterator(candidate);
    }
    template<class SearchKey, class Order = Compare, class = typename Order::is_transparent>
    const_iterator find(const SearchKey& search) const { return const_iterator(const_cast<tree*>(this)->find(search)); }
    pair<iterator, iterator> equal_range(const Key& search) {
        return pair<iterator, iterator>(lower_bound(search), upper_bound(search));
    }
    pair<const_iterator, const_iterator> equal_range(const Key& search) const {
        return pair<const_iterator, const_iterator>(lower_bound(search), upper_bound(search));
    }
    size_type count(const Key& search) const {
        return size_type(stl::distance(lower_bound(search), upper_bound(search)));
    }

    void erase(iterator position) {
        tree_node_base* removed = tree_rebalance_erase(position.node_, root(), header_->left_, header_->right_);
        release_node(removed);
        --size_;
    }
    void erase(iterator first, iterator last) {
        if (first == begin() && last == end())
            clear();
        else
            while (first != last)
                erase(first++);
    }
    size_type erase(const Key& search) {
        pair<iterator, iterator> range = equal_range(search);
        size_type removed = size_type(stl::distance(range.first, range.second));
        erase(range.first, range.second);
        return removed;
    }
    void clear() {
        if (size_ != 0) {
            erase_subtree(root());
            header_->left_ = header_;
            root() = 0;
            header_->right_ = header_;
            size_ = 0;
        }
    }
    void swap(tree& other) {
        tree_node_base* header = header_;
        header_ = other.header_;
        other.header_ = header;
        size_type count = size_;
        size_ = other.size_;
        other.size_ = count;
        if (is_plain<Compare>::value) {
            unsigned char saved[sizeof(Compare)];
            byte_move(saved, &compare_, sizeof(Compare));
            byte_move(&compare_, &other.compare_, sizeof(Compare));
            byte_move(&other.compare_, saved, sizeof(Compare));
        } else {
            Compare compare = compare_;
            compare_ = other.compare_;
            other.compare_ = compare;
        }
    }
};
#pragma pack(pop)

} // namespace stl
