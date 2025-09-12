/*
** $Id: lstate.h,v 2.133.1.1 2017/04/19 17:39:34 roberto Exp $
** Global State
** See Copyright Notice in lua.h
*/

#ifndef lstate_h
#define lstate_h

#include "lua.h"

#include "lobject.h"
#include "ltm.h"
#include "lzio.h"


/*
    关于垃圾收集对象的一些注意事项：Lua中的所有对象在被释放之前必须以某种方式保持可访问性，
    因此所有对象总是属于这些列表中的一个（且只有一个），
    使用‘CommonHeader’的‘next’字段作为链接
** Some notes about garbage-collected objects: All objects in Lua must
** be kept somehow accessible until being freed, so all objects always
** belong to one (and only one) of these lists, using field 'next' of
** the 'CommonHeader' for the link:
**
** 'allgc': all objects not marked for finalization; 未标记为终结的所有对象
** 'finobj': all objects marked for finalization; 标记为终结的所有对象
** 'tobefnz': all objects ready to be finalized; 所有对象都准备好完成
** 'fixedgc': all objects that are not to be collected (currently
** only small strings, such as reserved words). 所有不需要收集的对象（目前只有小字符串，如保留字）
**
** Moreover, there is another set of lists that control gray objects.
** These lists are linked by fields 'gclist'. (All objects that
** can become gray have such a field. The field is not the same
** in all objects, but it always has this name.)  Any gray object
** must belong to one of these lists, and all objects in these lists
** must be gray:
**
** 'gray': regular gray objects, still waiting to be visited.
** 'grayagain': objects that must be revisited at the atomic phase.
**   That includes
**   - black objects got in a write barrier;
**   - all kinds of weak tables during propagation phase;
**   - all threads.
** 'weak': tables with weak values to be cleared;
** 'ephemeron': ephemeron tables with white->white entries;
** 'allweak': tables with weak keys and/or weak values to be cleared.
** The last three lists are used only during the atomic phase.

*/


struct lua_longjmp;  /* defined in ldo.c */


/*
** Atomic type (relative to signals) to better ensure that 'lua_sethook'
** is thread safe
*/
#if !defined(l_signalT)
#include <signal.h>
#define l_signalT	sig_atomic_t
#endif


/* extra stack space to handle TM calls and some other extras */
#define EXTRA_STACK   5


#define BASIC_STACK_SIZE        (2*LUA_MINSTACK)


/* kinds of Garbage Collection */
#define KGC_NORMAL	0
#define KGC_EMERGENCY	1	/* gc was forced by an allocation failure */


typedef struct stringtable {
  TString **hash;
  int nuse;  /* number of elements 当前有多少个经过内部化处理的短字符串， */
  int size; /*内部的hash数组的大小。*/
} stringtable;


/*
   一个调用的信息。
   当线程产生时，‘func’被调整为假装顶部函数的堆栈中只有产生的值。
   在这种情况下，实际的‘func’值保存在‘extra’字段中。

   当一个函数使用延续函数调用另一个函数时，‘extra’保留函数索引，以便在出现错误时，可以使用正确的顶部调用延续函数
** Information about a call.
** When a thread yields, 'func' is adjusted to pretend that the
** top function has only the yielded values in its stack; in that
** case, the actual 'func' value is saved in field 'extra'.
** When a function calls another with a continuation, 'extra' keeps
** the function index so that, in case of errors, the continuation
** function can be called with the correct top.
*/
typedef struct CallInfo {
  StkId func;  /* 栈中的函数索引  function index in the stack */
  StkId	top;  /* 当前函数的top top for this function */
  struct CallInfo *previous, *next;  /*动态调用链接 dynamic call link */
  union {
    struct {  /* 只是为lua函数 only for Lua functions */
      StkId base;  /* base for this function 其指向了Lua闭包实例的下⼀个栈位置*/
      const Instruction *savedpc;/* 指向了Proto结构的code列表中的第⼀个指令*/
    } l; 
    struct {  /* only for C functions */
      lua_KFunction k;  /* continuation in case of yields */
      ptrdiff_t old_errfunc;
      lua_KContext ctx;  /* context info. in case of yields */
    } c;
  } u;
  ptrdiff_t extra;
  short nresults;  /* expected number of results from this function */
  unsigned short callstatus;
} CallInfo;


/*
** Bits in CallInfo status
*/
#define CIST_OAH	(1<<0)	/* 允许hook的原始值 original value of 'allowhook' */
#define CIST_LUA	(1<<1)	/* 调用在执行lua函数 call is running a Lua function */
#define CIST_HOOKED	(1<<2)	/* call is running a debug hook */
#define CIST_FRESH	(1<<3)	/* call is running on a fresh invocation
                                   of luaV_execute */
#define CIST_YPCALL	(1<<4)	/* 调用 call is a yieldable protected call */
#define CIST_TAIL	(1<<5)	/*  call was tail called */
#define CIST_HOOKYIELD	(1<<6)	/* last hook called yielded */
#define CIST_LEQ	(1<<7)  /* using __lt for __le */
#define CIST_FIN	(1<<8)  /* call is running a finalizer */

#define isLua(ci)	((ci)->callstatus & CIST_LUA)

/* assume that CIST_OAH has offset 0 and that 'v' is strictly 0/1 */
#define setoah(st,v)	((st) = ((st) & ~CIST_OAH) | (v))
#define getoah(st)	((st) & CIST_OAH)


/*
** 'global state', shared by all threads of this state
*/
typedef struct global_State {
  lua_Alloc frealloc;  /* function to reallocate memory */
  void *ud;         /* auxiliary data to 'frealloc' */

  /*
    虚拟机预设内存总大小。totalbytes并不是虚拟机真实的内存大小，
    为了避免频繁执行GC步骤，Lua虚拟机会预先“借贷”一部分内存，再将借贷值的绝对值加到
    totalbytes变量中，并且让GCdebt变量减去“借贷”值的绝对值。每当调用luaC_newobj函数
    创建新的GCObject时，会将新开辟的内存大小加到GCdebt变量中。当GCdebt的值小于0时，
    不触发GC步骤操作；当GCdebt变量大于0时，触发执行GC步骤操作。
  
  */
  l_mem totalbytes;  /* number of bytes currently allocated - GCdebt */

  /*
    GC的借贷值。Lua虚拟机真实的内存大小是totalbytes+GCdebt的结果。
  */
  l_mem GCdebt;  /* 已分配的字节尚未由收集器补偿 bytes allocated not yet compensated by the collector */
  
  /*
    一次GC步骤操作可能会调用若干次GC模块的single_step函数。
    每次执行single_step函数，处理的内存总量会被记录在GCmemtrav变量中。每当
    single_step函数执行完时，它会返回，然后被置为0。返回值会被累加到临时变量中，
    当临时变量达到一定值的时候，会退出GC步骤操作。
  */
  lu_mem GCmemtrav;  /* memory traversed by the GC */

  /*
    一轮GC结束之后，Lua虚拟机的实际内存大小会被赋值到这个变量中。
    在sweep阶段结束后，totalbytes会默认被设置成GCestimate的两倍，
    并且GCdebt的值为-GCestimate的值，然后进入pause阶段。这里的操作
    会影响下一轮GC开始的时机。GCdebt的值可以通过GCpause参数来调节。
  */
  lu_mem GCestimate;  /* an estimate of the non-garbage memory in use */
  stringtable strt;  /* hash table for strings  初始化128 Lua虚拟机在创建以后，会⽣成⼀个⼤⼩是2的n次幂的数组*/
  TValue l_registry;
  unsigned int seed;  /* randomized seed for hashes */
  lu_byte currentwhite;


  lu_byte gcstate;  /*开启新一轮GC之后，当前GC所处的阶段(pause,propagate,atomic,sweep等) state of garbage collector */
  lu_byte gckind;  /* kind of GC running */
  lu_byte gcrunning;  /* GC是否在运行 true if GC is running */


  GCObject *allgc;  /* 所有垃圾收集对象 list of all collectable objects */
  GCObject **sweepgc;  /* current position of sweep in list */
  GCObject *finobj;  /* list of collectable objects with finalizers */
  GCObject *gray;  /* 灰色对象列表 list of gray objects */
  GCObject *grayagain;  /* list of objects to be traversed atomically */
  GCObject *weak;  /* list of tables with weak values */
  GCObject *ephemeron;  /* list of ephemeron tables (weak keys) */
  GCObject *allweak;  /* list of all-weak tables */

  /*
    在atomic阶段，所有被标记为白色且在finobjs表中的GCObject,会被放入
    tobefnz列表中。在atomic阶段之后的GC处理中，这个列表中的对象会被逐个还行_gc函数，
    然后会重新插入allgc链表，并在下一轮GC中被清除。
  */
  GCObject *tobefnz;  /* list of userdata to be GC */
  GCObject *fixedgc;  /* lua关键字是不能被gc回收的，在虚拟机实例被销毁时，再进行释放操作。 list of objects not to be collected */


  struct lua_State *twups;  /* list of threads with open upvalues */
  unsigned int gcfinnum;  /* number of finalizers to call in each GC step */

  /*
    默认值为200.值越大每一轮GC的间隔会越长，值越小每一轮GC的间隔会越小。
    200的含义是指：一轮GC结束后，lua虚拟机的内存大小达到上一轮GC结束时刻lua
    虚拟机实际内存的两倍时，才开始下一轮GC,同样的，如果调整成300就是3倍，
    调整成400就是4倍。如果调整成100，几乎是立即开始。
  */
  int gcpause;  /* size of pause between successive GCs */

  /*
    新一轮GC开始之后，用于调节GC步骤触发间隔以及单次GC步骤处理
    GCObject的数量用的。值越大间隔越小，单次GC步骤处理的GCObject越多，GC越积极。
    值越小间隔越大，单次GC步骤处理的GCObject的数量越少，GC越消极。它默认值为200
  */
  int gcstepmul;  /* GC 'granularity' */
  lua_CFunction panic;  /* to be called in unprotected errors */
  struct lua_State *mainthread;
  const lua_Number *version;  /* pointer to version number */
  TString *memerrmsg;  /* memory-error message */
  TString *tmname[TM_N];  /* array with tag-method names */
  struct Table *mt[LUA_NUMTAGS];  /* metatables for basic types */
  TString *strcache[STRCACHE_N][STRCACHE_M];  /* cache for strings in API */
} global_State;


/*
** 'per thread' state
*/
struct lua_State {
  CommonHeader;
  unsigned short nci;  /* number of items in 'ci' list */
  lu_byte status;
  StkId top;  /* 第一个空闲的槽位 first free slot in the stack */
  global_State *l_G;
  CallInfo *ci;  /* call info for current function */
  const Instruction *oldpc;  /* last pc traced */
  StkId stack_last;  /* last free slot in the stack */
  StkId stack;  /* stack base */
  UpVal *openupval;  /* list of open upvalues in this stack */
  GCObject *gclist;
  struct lua_State *twups;  /* list of threads with open upvalues */
  struct lua_longjmp *errorJmp;  /* current error recover point */
  CallInfo base_ci;  /* CallInfo for first level (C calling Lua) */
  volatile lua_Hook hook;
  ptrdiff_t errfunc;  /* current error handling function (stack index) */
  int stacksize;
  int basehookcount;
  int hookcount;
  unsigned short nny;  /* number of non-yieldable calls in stack */
  unsigned short nCcalls;  /* number of nested C calls */
  l_signalT hookmask;
  lu_byte allowhook;
};


#define G(L)	(L->l_G)


/*
** Union of all collectable objects (only for conversions)
  所有可收集对象的联合（仅用于转换）
*/
union GCUnion {
  GCObject gc;  /* common header 5.1是 GCHeader*/
  struct TString ts;
  struct Udata u;
  union Closure cl;
  struct Table h;
  struct Proto p;
  struct lua_State th;  /* thread */
};


#define cast_u(o)	cast(union GCUnion *, (o))

/* macros to convert a GCObject into a specific value */
#define gco2ts(o)  \
	check_exp(novariant((o)->tt) == LUA_TSTRING, &((cast_u(o))->ts))
#define gco2u(o)  check_exp((o)->tt == LUA_TUSERDATA, &((cast_u(o))->u))
#define gco2lcl(o)  check_exp((o)->tt == LUA_TLCL, &((cast_u(o))->cl.l))
#define gco2ccl(o)  check_exp((o)->tt == LUA_TCCL, &((cast_u(o))->cl.c))
#define gco2cl(o)  \
	check_exp(novariant((o)->tt) == LUA_TFUNCTION, &((cast_u(o))->cl))
#define gco2t(o)  check_exp((o)->tt == LUA_TTABLE, &((cast_u(o))->h))
#define gco2p(o)  check_exp((o)->tt == LUA_TPROTO, &((cast_u(o))->p))
#define gco2th(o)  check_exp((o)->tt == LUA_TTHREAD, &((cast_u(o))->th))

/*
 #define sethvalue(L,obj,x) \
  { TValue *io = (obj); Table *x_ = (x); \
    val_(io).gc = obj2gco(x_); settt_(io, ctb(LUA_TTABLE)); \
    checkliveness(L,io); }
*/
/*
     #define cast_u(o)	cast(union GCUnion *, (o))
     #define obj2gco(v) \
	    check_exp(novariant((v)->tt) < LUA_TDEADKEY, (&(cast_u(v)->gc)))

*/
/* 
   macro to convert a Lua object into a GCObject
   Lua对象转换成GC对象
 */
#define obj2gco(v) \
	check_exp(novariant((v)->tt) < LUA_TDEADKEY, (&(cast_u(v)->gc)))


/* actual number of total bytes allocated */
#define gettotalbytes(g)	cast(lu_mem, (g)->totalbytes + (g)->GCdebt)

LUAI_FUNC void luaE_setdebt (global_State *g, l_mem debt);
LUAI_FUNC void luaE_freethread (lua_State *L, lua_State *L1);
LUAI_FUNC CallInfo *luaE_extendCI (lua_State *L);
LUAI_FUNC void luaE_freeCI (lua_State *L);
LUAI_FUNC void luaE_shrinkCI (lua_State *L);


#endif

