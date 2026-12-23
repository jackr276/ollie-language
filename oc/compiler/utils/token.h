/**
 * Author: Jack Robbins
 *
 * This structure defines all of the tokens used in the language
*/

#ifndef OLLIE_TOKEN_H
#define OLLIE_TOKEN_H

#include <sys/types.h>
#include "dynamic_string/dynamic_string.h"

//Total number of keywords in ollie
#define KEYWORD_COUNT 66

//Forward declare the lexitem struct
typedef struct lexitem_t lexitem_t;

/**
 * All valid tokens in Ollie
 */
typedef enum {
	BLANK = 0,
	START, /* start token */
	LET,
	DECLARE,
	BOOL,
	ALIAS,
	WHEN,
	IN,
	IDLE,
	MUT,
	DEFER,
	ASM,
	ASM_STATEMENT,
	IF,
	MACRO,
	ENDMACRO,
	ELSE,
	DO,
	WHILE,
	UNION,
	FOR,
	LOOP,
	AT,
	CASE,
	BREAK,
	CONTINUE,
	DEFAULT,
	SWITCH,
	FN,
	REGISTER,
	TYPESIZE,
	SIZEOF,
	SIZE,
	RETURN,
	JUMP,
	DOUBLE_AND,
	DOUBLE_OR,
	SINGLE_AND, /* & */
	SINGLE_OR,
	COLONEQ, /* := */
	COLONCOLON, /* :: */
	PLUSEQ, // +=
	MINUSEQ, // -=
	STAREQ, // *=
	SLASHEQ, // /=
	MODEQ, // %=
	OREQ, // |=
	ANDEQ, // &=
	XOREQ, // ^=
	LSHIFTEQ, // <<=
	RSHIFTEQ, // >>=
	DOT,
	PLUS,
	PLUSPLUS,
	DEFINE,
	AS,
	ENUM,
	STRUCT,
	MINUS,
	MINUSMINUS,
	STAR,
	F_SLASH,
	MOD,
	EXCLAMATION,
	B_NOT,
	IDENT,
	POUND, /* # */
	FUNC_CONST,
	INT_CONST,
	//Forced to unsigned
	INT_CONST_FORCE_U,
	LONG_CONST_FORCE_U,
	SHORT_CONST,
	SHORT_CONST_FORCE_U,
	BYTE_CONST,
	BYTE_CONST_FORCE_U,
	LONG_CONST,
	FLOAT_CONST,
	DOUBLE_CONST,
	STR_CONST,
	REL_ADDRESS_CONST, // For when we store things like .LC pointers(think global char*)
	PADDING_CONST, // A padding const that represents the .zero for us in struct initializers
	CHAR_CONST,
	L_PAREN,
	R_PAREN,
	L_CURLY,
	R_CURLY,
	L_BRACKET,
	R_BRACKET,
	L_SHIFT,
	R_SHIFT,
	EQUALS,
	CARROT,
	QUESTION, /* ? */
	DOUBLE_EQUALS, /* == */
	NOT_EQUALS,
	G_THAN,
	L_THAN,
	G_THAN_OR_EQ,
	L_THAN_OR_EQ,
	COLON,
	COMMA,
	SEMICOLON,
	DOLLAR, /* $ */
	ARROW, /* -> */
	FAT_ARROW, /* => */
	LEXER_ERROR, // A special token that denotes a lexer error
	ERROR,
	DONE,
	VOID,
	U8,
	I8,
	U16,
	I16,
	U32,
	I32,
	U64,
	I64,
	F32,
	F64,
	F128, //A 128 bit type that allows us to copy 16 bytes at a time
	SYSCALL,
	CHAR,
	PUB,
	RAISE, //Error raising
	RAISES, //For function definition
	HANDLE, //Error handling
	IGNORE, //For swallowing errors
	PARAMS, //Elaborative parameter keyword
	PARAMCOUNT, //Get the elaborative param count
	IMPORT,
	MODULE,
	TRUE_CONST,
	FALSE_CONST,
	STATIC, //For static variables
	INLINE,
	NAMESPACE,
	MACRO_PARAM, //The special macro param token is used to show that we are a parameter
	STACK_PASSED_PARAM_OFFSET, //Special constant type that will display the stack offset of a passed param
	OUNIT, //Special token for ollie unit testing
	FAIL_TO_COMPILE, //Flag to OUNIT that we expect this file to fail to compile
	EXIT_STATUS, //Flag to OUNIT that we want to check the exit status as part of this test
} ollie_token_t;


/**
 * The lexitem_t struct holds everything that we could possibly
 * need for one lexitem in the language
 */
struct lexitem_t {
	//The string(lexeme) that got us this token
	dynamic_string_t lexeme;
	//This union will hold all of the constant values
	//that a lexitem could possibly have
	union {
		double double_value;
		float float_value;
		u_int64_t unsigned_long_value;
		int64_t signed_long_value;
		/**
		 * Special storage for the parameter number in the event that
		 * we have a macro. This is and will only ever be used for macros
		 */
		u_int32_t parameter_number;
		u_int32_t unsigned_int_value;
		int32_t signed_int_value;
		u_int16_t unsigned_short_value;
		int16_t signed_short_value;
		u_int8_t unsigned_byte_value;
		int8_t signed_byte_value;
		char char_value;
	} constant_values;
	//The line number of the source that we found it on
	u_int32_t line_num;
	//The token associated with this item
	ollie_token_t tok;
	//Should this lexitem be ignored? This is mainly used
	//by the preprocessor during it's traversal of the token
	//streams
	u_int8_t ignore;
};


/**
 * Helper initializer for blank lexitems
 */
#define BLANK_LEXITEM (lexitem_t){NULL_DYNAMIC_STRING, {0}, 0, BLANK, 0}

#endif /* OLLIE_TOKEN_H */
