/*
** $Id: llex.h,v 1.79.1.1 2017/04/19 17:20:42 roberto Exp $
** Lexical Analyzer
** See Copyright Notice in lua.h
*/

#ifndef llex_h
#define llex_h

#include "lobject.h"
#include "lzio.h"

/*
  为什么取257开始？由于有很多token类型(主要是单个字符
  就能表示的token) 是直接通过ascii码来表示的，
  为了避免和ascii码冲突，因此这里直接从257开始。
*/
#define FIRST_RESERVED	257


#if !defined(LUA_ENV)
#define LUA_ENV		"_ENV"
#endif


/*
* WARNING: if you change the order of this enumeration,
* grep "ORDER RESERVED"
*/
enum RESERVED {
  /* terminal symbols denoted by reserved words */
  TK_AND = FIRST_RESERVED, TK_BREAK,
  TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR, TK_FUNCTION,
  TK_GOTO, TK_IF, TK_IN, TK_LOCAL, TK_NIL, TK_NOT, TK_OR, TK_REPEAT,
  TK_RETURN, TK_THEN, TK_TRUE, TK_UNTIL, TK_WHILE,
  /* other terminal symbols */
  TK_IDIV, TK_CONCAT, TK_DOTS, TK_EQ, TK_GE, TK_LE, TK_NE,
  TK_SHL, TK_SHR,
  TK_DBCOLON, TK_EOS,
  TK_FLT, TK_INT, TK_NAME, TK_STRING
};

/* number of reserved words */
#define NUM_RESERVED	(cast(int, TK_WHILE-FIRST_RESERVED+1))


/*
  整数，浮点数，字符串中的一种
  在众多的类型中，只有几种需要保存值到token实例中，
  他们分别是TK_NAME,TK_FLOAT,TK_INT和TK_STRING
*/
typedef union {
  lua_Number r; //存放浮点型数据，
  lua_Integer i; //存放整型数据
  TString *ts; //存放标识符和字符串的值
} SemInfo;  /* 语义信息 semantics information */


typedef struct Token {
  int token; //token枚举值，
  SemInfo seminfo; //token的值 存储含有值的token的值
} Token;


/* state of the lexer plus state of the parser when shared by all
   functions */
typedef struct LexState {
  int current;  /* 当前读出来的字符的ascii码 current character (charint) */
  int linenumber;  /* input line counter 当前处理到哪一行*/
  int lastline;  /* line of last token 'consumed' */
  Token t;  /* current token  通过luaX_next接⼝读出来的token会被存放在LexState结构的t变量⾥，以供语法分析器晚些时
候使⽤。*/
  Token lookahead;  /* look ahead token */
  struct FuncState *fs;  /* current function (parser) */
  struct lua_State *L;
  ZIO *z;  /* input stream */

  /*
    当前的token被识别为TK_FLOAT,TK_INT,TK_NAME 或TK_STRING时，
    buffer会理事存放被读出来的字符，待token识别完毕后，再赋值到token结构的seminfo变量中。
  */
  Mbuffer *buff;  /* buffer for tokens */
  Table *h;  /* to avoid collection/reuse strings */
  struct Dyndata *dyd;  /* dynamic structures used by the parser */
  TString *source;  /* current source name */
  TString *envn;  /* 环境变量名称 比如_ENV 在luaX_setinput 方法中赋值 environment variable name */
} LexState;


LUAI_FUNC void luaX_init (lua_State *L);
LUAI_FUNC void luaX_setinput (lua_State *L, LexState *ls, ZIO *z,
                              TString *source, int firstchar);
LUAI_FUNC TString *luaX_newstring (LexState *ls, const char *str, size_t l);
LUAI_FUNC void luaX_next (LexState *ls);
LUAI_FUNC int luaX_lookahead (LexState *ls);
LUAI_FUNC l_noret luaX_syntaxerror (LexState *ls, const char *s);
LUAI_FUNC const char *luaX_token2str (LexState *ls, int token);


#endif
