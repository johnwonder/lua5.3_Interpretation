/*
** $Id: lstring.c,v 2.56.1.1 2017/04/19 17:20:42 roberto Exp $
** String table (keeps all strings handled by Lua)
** See Copyright Notice in lua.h
*/

#define lstring_c
#define LUA_CORE

#include "lprefix.h"


#include <string.h>

#include "lua.h"

#include "ldebug.h"
#include "ldo.h"
#include "lmem.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"


#define MEMERRMSG       "not enough memory"


/*
** Lua will use at most ~(2^LUAI_HASHLIMIT) bytes from a string to
** compute its hash
*/
#if !defined(LUAI_HASHLIMIT)
#define LUAI_HASHLIMIT		5
#endif


/*
** equality for long strings
*/
int luaS_eqlngstr (TString *a, TString *b) {
  size_t len = a->u.lnglen;
  lua_assert(a->tt == LUA_TLNGSTR && b->tt == LUA_TLNGSTR);

  //长字符串对比，因为不会被缓存，所以，只能先对比长度是否相同，相同情况下，再对比字符串内容是否相同，相同那么就证明两个长字符串是一样的。
  return (a == b) ||  /* same instance or... */
    ((len == b->u.lnglen) &&  /* equal length and ... */
     (memcmp(getstr(a), getstr(b), len) == 0));  /* equal contents */
}


unsigned int luaS_hash (const char *str, size_t l, unsigned int seed) {

  //对传入的hash种子，和字符串的长度进行了xor运算。
  unsigned int h = seed ^ cast(unsigned int, l);

  //LUAI_HASHLIMIT =5 也就是 l 如果是 32 = 100000 右移5位是1 
  //那么如果小于32 也就是右移5位变为0 ，也就是小于32byte的字符串都会参与hash运算
  size_t step = (l >> LUAI_HASHLIMIT) + 1;
  for (; l >= step; l -= step)
    h ^= ((h<<5) + (h>>2) + cast_byte(str[l - 1]));
  return h;
}


unsigned int luaS_hashlongstr (TString *ts) {
  lua_assert(ts->tt == LUA_TLNGSTR);

  //针对长字符串 ，标识字符串是否已经计算过hash值，1计算过，0没有。
  if (ts->extra == 0) {  /* no hash? */
    ts->hash = luaS_hash(getstr(ts), ts->u.lnglen, ts->hash);
    ts->extra = 1;  /* now it has its hash */
  }
  return ts->hash;
}


/*
** resizes the string table
   调整字符串表的大小
*/
void luaS_resize (lua_State *L, int newsize) {
  int i;
  stringtable *tb = &G(L)->strt;

  //如果新的大小 大于原来的大小 ，那就扩大
  if (newsize > tb->size) {  /* grow table if needed */
    luaM_reallocvector(L, tb->hash, tb->size, newsize, TString *);
    for (i = tb->size; i < newsize; i++)
      tb->hash[i] = NULL;
  }
  for (i = 0; i < tb->size; i++) {  /* rehash */

    //获取原来的字符串指针
    TString *p = tb->hash[i];
    /*
       然后把槽位置NULL，这一步很关键，因为如果不把槽位置空，对取出的字符串对象链表重新rehash，就有可能导致死循环，
       比如，某个槽位存的是链表a->b->c->NULL，如果不对槽位置NULL，就rehash，那么有可能a会rehash到之前的槽位，然后指向槽位的第一个元素a，
       这样就变成了自己指向自己，最终在槽位中形成的链表就是 c->b->a->a，那么下次查询字符串对象a时，就会出现死循环了
    */
    tb->hash[i] = NULL;
    while (p) {  /* for each node in the list */
      TString *hnext = p->u.hnext;  /* save next */
      unsigned int h = lmod(p->hash, newsize);  /* new position */
      p->u.hnext = tb->hash[h];  /* chain it */
      tb->hash[h] = p;
      p = hnext;
    }
  }
  if (newsize < tb->size) {  /* shrink table if needed */
    /* vanishing slice should be empty */
    lua_assert(tb->hash[newsize] == NULL && tb->hash[tb->size - 1] == NULL);
    luaM_reallocvector(L, tb->hash, tb->size, newsize, TString *);
  }

  tb->size = newsize;
}


/*
** Clear API string cache. (Entries cannot be empty, so fill them with
** a non-collectable string.)
*/
void luaS_clearcache (global_State *g) {
  int i, j;
  for (i = 0; i < STRCACHE_N; i++)
    for (j = 0; j < STRCACHE_M; j++) {
    if (iswhite(g->strcache[i][j]))  /* will entry be collected? */
      g->strcache[i][j] = g->memerrmsg;  /* replace it with something fixed */
    }
}


/*

 
** Initialize the string table and the string cache
*/
void luaS_init (lua_State *L) {
  global_State *g = G(L);
  int i, j;
  /*
     给全局字符串strt重新调整大小用的
   这个全局字符串表只是给短字符串用，并且第二个字段大小必须是2的n次方
  */
  luaS_resize(L, MINSTRTABSIZE);  /*string表的初始化大小 128 initial size of string table */
  /* 预创建内存错误消息的字符串 pre-create memory-error message */
  g->memerrmsg = luaS_newliteral(L, MEMERRMSG);
  luaC_fix(L, obj2gco(g->memerrmsg));  /* 不能被回收 it should never be collected */


  for (i = 0; i < STRCACHE_N; i++)  /* fill cache with valid strings */
    for (j = 0; j < STRCACHE_M; j++)
      g->strcache[i][j] = g->memerrmsg;
}



/*
** creates a new string object
  长字符串创建时，hash字段只是赋值为 g->seed，
   不会进行计算，因为长字符串计算哈希值，可能会相对短字符串消耗更多的时间，而且也不一定会做为表中的key，所以没必要预先计算
*/
static TString *createstrobj (lua_State *L, size_t l, int tag, unsigned int h) {
  TString *ts;
  GCObject *o;
  //字符串的总大小
  size_t totalsize;  /* total size of TString object */

  //包含TString 加字符串的大小
  totalsize = sizelstring(l);
  o = luaC_newobj(L, tag, totalsize);
  ts = gco2ts(o);
  ts->hash = h;
  /*针对短字符串 ，标识当前字符串是不是 lua 的保留字。*/
  ts->extra = 0;
  getstr(ts)[l] = '\0';  /* ending 0 */
  return ts;
}


TString *luaS_createlngstrobj (lua_State *L, size_t l) {
  TString *ts = createstrobj(L, l, LUA_TLNGSTR, G(L)->seed);
  ts->u.lnglen = l;
  return ts;
}


void luaS_remove (lua_State *L, TString *ts) {
  stringtable *tb = &G(L)->strt;
  TString **p = &tb->hash[lmod(ts->hash, tb->size)];
  while (*p != ts)  /* find previous element */
    p = &(*p)->u.hnext;
  *p = (*p)->u.hnext;  /* remove element from its list */
  tb->nuse--;
}


/*
** checks whether short string exists and reuses it or creates a new one

   字符串内部化的本质是将字符串缓存起来，所有拥有相同内容的字符串共享一个副本。
   其步骤是：计算字符串body的哈希值后，放入一个哈希表中；以后要用到相同的字符串时，
   则直接返回该字符串的指针，以做到字符串共享，提示lua的运行效率。
   这种方式只适用于短字符串，也就是前面说的字符串body小于40byte的字符串。

   要理解字符串内部化，首先要熟悉字符串内部化实现的基础。lua虚拟机在创建以后，会生成一个大小是2
   的n次幂的数组。这个数组作为短字符串的哈希表，它被称为strt(string table)。
*/
static TString *internshrstr (lua_State *L, const char *str, size_t l) {
  TString *ts;
  global_State *g = G(L);

  /*
    Lua的哈希运算，主要针对Body部分，Header并不参与哈希计算。计算出的哈希值将被
    记录在字符串Header内的哈希变量中

    哈希运算的目的是为每一个字符串生成相同长度，不同值的字符串或者是数值。
    输入的字符串只要有细微的差别都能做到哈希值的极大不同。哈希值通常是用来识别不同字符串的。

    对于hash字段，我们知道，一个字符串对应一个hash值。而且再算多次hash值也是不会变的。而短字符串和长字符计算hash值的时机会不一样。
    短字符串会在创建时计算一次，然后赋值给 hash，因为短字符串往往会做为一个表中的 key，所以预先计算 hash 值。
  */
  unsigned int h = luaS_hash(str, l, g->seed);

  //去hash表里找 
  TString **list = &g->strt.hash[lmod(h, g->strt.size)];
  lua_assert(str != NULL);  /* otherwise 'memcmp'/'memcpy' are undefined */

  //去链表里找
  for (ts = *list; ts != NULL; ts = ts->u.hnext) {

    //长度相同并且 比较内存相同
    /*
      而在 internshrstr() 接口中，判断字符串是否在哈希表缓存时，用的是 memcmp() 接口，因为能来到这里，
      说明要查找的字符串肯定是短字符串，所以也就知道缓存中字符串对象的长度，为了提高性能，先对比两者长度，再对比字符串内容是否相同。
    */
    if (l == ts->shrlen &&
        (memcmp(str, getstr(ts), l * sizeof(char)) == 0)) {
      /* found! */
      //找到字符串了。
      if (isdead(g, ts))  /* dead (but not collected yet)? */
        changewhite(ts);  /* resurrect it 恢复它*/
      return ts;
    }
  }

  /*
    到这里就代表不存在短字符串对象

    先判断缓存的短字符串对象个数是否超过了哈希表的长度
    ，且哈希表长度没有超过 MAX_INT/2大小时，就触发一次扩容，扩容大小为原先的2倍

    在创建初始化虚拟机时，会预先扩容，哈希表数组大小为128。

    在gc时，会检查字符串对象个数是否小于哈希表大小的1/4，如果满足，就会对哈希表缩容，大小为原先的一半。
  */

  //如果字符串数量大于等于 
  if (g->strt.nuse >= g->strt.size && g->strt.size <= MAX_INT/2) {
    luaS_resize(L, g->strt.size * 2);
    //重新计算当前字符串在哈希表的槽位
    list = &g->strt.hash[lmod(h, g->strt.size)];  /* recompute with new size */
  }

  ts = createstrobj(L, l, LUA_TSHRSTR, h);
  memcpy(getstr(ts), str, l * sizeof(char));
  ts->shrlen = cast_byte(l);

  //链表
  ts->u.hnext = *list;
  *list = ts;
  g->strt.nuse++;
  return ts;
}


/*
** new string (with explicit length)
  
   从lua-5.2.1开始，字符串就分长字符串和短字符串了。其中短字符串会进行
   充分的哈希运算并进行内部化处理，借以提高lua虚拟机对字符串操作的效率
   和节约内存（尽可能去开辟新内存）。而长字符串则不进行充分的哈希运算，且不进行内部化处理。

   在lua中，字符串body长度小于或等于40byte的是短字符串，大于40b的是长字符串。

   lua在C语言层面，计算字符串的大小本质上是计算出字符串header和body的总大小(单位是byte)
*/
TString *luaS_newlstr (lua_State *L, const char *str, size_t l) {

  //小于等于40是短字符串
  if (l <= LUAI_MAXSHORTLEN)  /* short string? */
    return internshrstr(L, str, l);
  else {
    TString *ts;
    if (l >= (MAX_SIZE - sizeof(TString))/sizeof(char))
      luaM_toobig(L);

    //长字符串不缓存
    ts = luaS_createlngstrobj(L, l);
    memcpy(getstr(ts), str, l * sizeof(char));
    return ts;
  }
}


/*
** Create or reuse a zero-terminated string, first checking in the
** cache (using the string address as a key). The cache can contain
** only zero-terminated strings, so it is safe to use 'strcmp' to
** check hits.
  创建或重用以零结尾的字符串，首先在缓存中检查（使用字符串地址作为键）。缓存可以包含
  只有以零结尾的字符串，所以使用‘strcmp’检查命中是安全的
*/
TString *luaS_new (lua_State *L, const char *str) {

  /*
   答案是不一定，因为str 有可能是从堆分配的，
   这个时候，即使他们内容一样，但地址也是不一样的，得到的槽位索引 i 值会不一样，相当于一个字符串对象，会有两个槽位去缓存
  
  */
  unsigned int i = point2uint(str) % STRCACHE_N;  /* hash */
  int j;

  /*
    
   int arr1[] = {1,2,3};
   int arr2[] = {1,2,4};
   int arr3[] = {1,2,3};
   int arr4[] = {1,2,3};
   int arr5[] = {1,2,3};
   int *i[5] = { arr1,arr2,arr3,arr4,arr5};

   int *j[5][2] = { {arr1,arr2},{arr1,arr1},{arr1,arr1},{arr1,arr1},{arr1,arr1}};

   printf("%d\n",i[0][2]);
   printf("%d\n",j[0][1][2]);//输出4
  
  */

  /*strcache内的字符串缓存保存⼀个GC周期，GC进⼊sweep阶段前清空*/
  TString **p = G(L)->strcache[i];
    //STRCACHE_M =2
  for (j = 0; j < STRCACHE_M; j++) {

    /*
    在luaS_new() 接口对比字符串是否在二维数组缓存中时，是用 strcmp() API接口，
    因为在这个接口中，二维表缓存，是不区分长短字符串对象的，所以直接比较两个字符串的内容是否相同
    */
    //命中直接返回
    if (strcmp(str, getstr(p[j])) == 0)  /* hit? */
      return p[j];  /* that is it */
  }
  /* normal route */
  //STRCACHE_M =2
  for (j = STRCACHE_M - 1; j > 0; j--)
    p[j] = p[j - 1];  /* move out last element */
  /* new element is first in the list */
  /*创建完字符串后 放入全局缓存的第一位置*/
  p[0] = luaS_newlstr(L, str, strlen(str));
  return p[0];
}


Udata *luaS_newudata (lua_State *L, size_t s) {
  Udata *u;
  GCObject *o;
  if (s > MAX_SIZE - sizeof(Udata))
    luaM_toobig(L);
  o = luaC_newobj(L, LUA_TUSERDATA, sizeludata(s));
  u = gco2u(o);
  u->len = s;
  u->metatable = NULL;
  setuservalue(L, u, luaO_nilobject);
  return u;
}

