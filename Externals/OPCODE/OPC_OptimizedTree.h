///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
/*
 *	OPCODE - Optimized Collision Detection
 *	Copyright (C) 2001 Pierre Terdiman
 *	Homepage: http://www.codercorner.com/Opcode.htm
 */
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
/**
 *	Contains code for optimized trees.
 *	\file		OPC_OptimizedTree.h
 *	\author		Pierre Terdiman
 *	\date		March, 20, 2001
 */
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Include Guard
#ifndef __OPC_OPTIMIZEDTREE_H__
#define __OPC_OPTIMIZEDTREE_H__

//! Common interface for a node of an implicit tree
#define IMPLEMENT_IMPLICIT_NODE(baseclass, volume)\
public:\
    /* Constructor / Destructor */\
    inline_ baseclass() : mData(0) {}\
    inline_ ~baseclass() {}\
    /* Leaf test */\
    inline_ BOOL IsLeaf() const { return (BOOL)(mData & 1); }\
    /* Data access */\
    inline_ const baseclass* GetPos() const { return (baseclass*)mData; }\
    inline_ const baseclass* GetNeg() const { return ((baseclass*)mData) + 1; }\
    inline_ udword GetPrimitive() const { return udword(mData >> 1); }\
    /* Stats */\
    inline_ size_t GetNodeSize() const { return SIZEOFOBJECT; }\
    volume mAABB;\
    uintptr_t mData;

//! Common interface for a node of a no-leaf tree
#define IMPLEMENT_NOLEAF_NODE(baseclass, volume)\
public:\
    /* Constructor / Destructor */\
    inline_ baseclass() : mData(0), mData2(0) {}\
    inline_ ~baseclass() {}\
    /* Leaf tests */\
    inline_ BOOL HasLeaf() const { return (BOOL)(mData & 1); }\
    inline_ BOOL HasLeaf2() const { return (BOOL)(mData2 & 1); }\
    /* Data access */\
    inline_ const baseclass* GetPos() const { return (baseclass*)mData; }\
    inline_ const baseclass* GetNeg() const { return (baseclass*)mData2; }\
    inline_ udword GetPrimitive() const { return udword(mData >> 1); }\
    inline_ udword GetPrimitive2() const { return udword(mData2 >> 1); }\
    /* Stats */\
    inline_ size_t GetNodeSize() const { return SIZEOFOBJECT; }\
    volume mAABB;\
    uintptr_t mData;\
    uintptr_t mData2;

class OPCODE_API AABBCollisionNode
{
    IMPLEMENT_IMPLICIT_NODE(AABBCollisionNode, CollisionAABB)

    inline_ float GetVolume() const { return mAABB.mExtents.x * mAABB.mExtents.y * mAABB.mExtents.z; }
    inline_ float GetSize() const { return mAABB.mExtents.SquareMagnitude(); }
    inline_ udword GetRadius() const
    {
        udword* Bits = (udword*)&mAABB.mExtents.x;
        udword Max = Bits[0];
        if (Bits[1] > Max)
            Max = Bits[1];
        if (Bits[2] > Max)
            Max = Bits[2];
        return Max;
    }

    // NB: using the square-magnitude or the true volume of the box, seems to yield better results
    // (assuming UNC-like informed traversal methods). I borrowed this idea from PQP. The usual "size"
    // otherwise, is the largest box extent. In SOLID that extent is computed on-the-fly each time it's
    // needed (the best approach IMHO). In RAPID the rotation matrix is permuted so that Extent[0] is
    // always the greatest, which saves looking for it at runtime. On the other hand, it yields matrices
    // whose determinant is not 1, i.e. you can't encode them anymore as unit quaternions. Not a very
    // good strategy.
};

class OPCODE_API AABBQuantizedNode
{
    IMPLEMENT_IMPLICIT_NODE(AABBQuantizedNode, QuantizedAABB)

    inline_ uword GetSize() const
    {
        const uword* Bits = mAABB.mExtents;
        uword Max = Bits[0];
        if (Bits[1] > Max)
            Max = Bits[1];
        if (Bits[2] > Max)
            Max = Bits[2];
        return Max;
    }
    // NB: for quantized nodes I don't feel like computing a square-magnitude with integers all
    // over the place.......!
};

// Телефоны (3.12): узел дерева уровня -- 32 байта вместо 40. Ссылка на потомка -- 32-битное смещение в байтах от
// самого узла (узлы лежат одним массивом), а не 64-битный указатель; на Кордоне 1,4 млн узлов. Формат на диске прежний.
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(__aarch64__))
#define OPC_COMPACT_NOLEAF
#endif

class OPCODE_API AABBNoLeafNode
{
#if defined(OPC_COMPACT_NOLEAF)
public:
    inline_ AABBNoLeafNode() : mData(0), mData2(0) {}
    inline_ ~AABBNoLeafNode() {}
    /* Leaf tests */
    inline_ BOOL HasLeaf() const { return (BOOL)(mData & 1); }
    inline_ BOOL HasLeaf2() const { return (BOOL)(mData2 & 1); }
    /* Data access */
    inline_ const AABBNoLeafNode* GetPos() const { return Child(mData); }
    inline_ const AABBNoLeafNode* GetNeg() const { return Child(mData2); }
    inline_ udword GetPrimitive() const { return mData >> 1; }
    inline_ udword GetPrimitive2() const { return mData2 >> 1; }
    inline_ void SetPos(const AABBNoLeafNode* child) { mData = Offset(child); }
    inline_ void SetNeg(const AABBNoLeafNode* child) { mData2 = Offset(child); }
    /* Stats */
    inline_ size_t GetNodeSize() const { return SIZEOFOBJECT; }
    CollisionAABB mAABB;
    udword mData;
    udword mData2;

private:
    inline_ const AABBNoLeafNode* Child(udword offset) const
    {
        return reinterpret_cast<const AABBNoLeafNode*>(reinterpret_cast<const char*>(this) + static_cast<int>(offset));
    }
    inline_ udword Offset(const AABBNoLeafNode* child) const
    {
        return static_cast<udword>(
            static_cast<int>(reinterpret_cast<const char*>(child) - reinterpret_cast<const char*>(this)));
    }
#else
    IMPLEMENT_NOLEAF_NODE(AABBNoLeafNode, CollisionAABB)

    inline_ void SetPos(const AABBNoLeafNode* child) { mData = (uintptr_t)child; }
    inline_ void SetNeg(const AABBNoLeafNode* child) { mData2 = (uintptr_t)child; }
#endif
};

class OPCODE_API AABBQuantizedNoLeafNode
{
    IMPLEMENT_NOLEAF_NODE(AABBQuantizedNoLeafNode, QuantizedAABB)
};

//! Common interface for a collision tree
#define IMPLEMENT_COLLISION_TREE(baseclass, volume)\
public:\
    /* Constructor / Destructor */\
    baseclass();\
    virtual ~baseclass();\
    /* Build from a standard tree */\
    virtual bool Build(AABBTree* tree);\
    /* Data access */\
    inline_ const volume* GetNodes() const { return mNodes; }\
    void* GetData() const override { return static_cast<void*>(mNodes); }\
    void SetData(void* ptr, udword nbNodes) override { mNodes = static_cast<volume*>(ptr); mNbNodes = nbNodes; }\
    /* Stats */\
    virtual size_t GetUsedBytes() const { return static_cast<size_t>(mNbNodes) * sizeof(volume); }\
    \
private:\
    volume* mNodes;

class OPCODE_API AABBOptimizedTree
{
public:
    // Constructor / Destructor
    AABBOptimizedTree() : mNbNodes(0) {}
    virtual ~AABBOptimizedTree() {}
    // Data access
    inline_ udword GetNbNodes() const { return mNbNodes; }
    virtual void* GetData() const = 0;
    virtual void SetData(void* ptr, udword nbNodes) = 0;
    virtual size_t GetUsedBytes() const = 0;
    virtual bool Build(AABBTree* tree) = 0;

protected:
    udword mNbNodes;
};

class OPCODE_API AABBCollisionTree : public AABBOptimizedTree
{
    IMPLEMENT_COLLISION_TREE(AABBCollisionTree, AABBCollisionNode)
};

class OPCODE_API AABBNoLeafTree : public AABBOptimizedTree
{
    IMPLEMENT_COLLISION_TREE(AABBNoLeafTree, AABBNoLeafNode)

public:
    // Переносит узлы в отображение файла (только компактные: смещения не зависят от адреса).
    size_t Offload();

private:
    size_t mMappedBytes = 0;
};

class OPCODE_API AABBQuantizedTree : public AABBOptimizedTree
{
    IMPLEMENT_COLLISION_TREE(AABBQuantizedTree, AABBQuantizedNode)

public:
    Point mCenterCoeff;
    Point mExtentsCoeff;
};

class OPCODE_API AABBQuantizedNoLeafTree : public AABBOptimizedTree
{
    IMPLEMENT_COLLISION_TREE(AABBQuantizedNoLeafTree, AABBQuantizedNoLeafNode)

public:
    Point mCenterCoeff;
    Point mExtentsCoeff;
};

#endif // __OPC_OPTIMIZEDTREE_H__
