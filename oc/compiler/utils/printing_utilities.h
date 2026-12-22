/**
 * Author: Jack Robbins
 * This header file defines some very basic enums for printing utilities
 */

#ifndef PRINTING_UTITILITIES_H
#define PRINTING_UTITILITIES_H

#include <stdio.h>
#include <sys/types.h>
#include <string.h>

/**
 * For variable printing, where we're printing
 * matters. The user must specify if it's
 * block or inline mode
 */
typedef enum{
	PRINTING_VAR_INLINE,
	PRINTING_VAR_BLOCK_HEADER,
	PRINTING_VAR_IN_INSTRUCTION,
	PRINTING_LIVE_RANGES,
	PRINTING_REGISTERS, //Use the allocate registers for this
} variable_printing_mode_t;


/**
 * Print a string constant while respecting escape sequences. This will
 * emit escaped sequences in the final product
 */
static inline void print_string_constant(FILE* fl, char* string_constant){
	int32_t length = strlen(string_constant);

	fprintf(fl, "\"");
	for(int32_t i = 0; i < length; i++){
		char ch = string_constant[i];

		switch(ch){
			case '\a': fprintf(fl, "\\007"); break;
			case '\b': fprintf(fl, "\\b"); break;
			case '\t': fprintf(fl, "\\t"); break;
			case '\n': fprintf(fl, "\\n"); break;
			case '\v': fprintf(fl, "\\v"); break;
			case '\f': fprintf(fl, "\\f"); break;
			case '\r': fprintf(fl, "\\r"); break;
			case '\\': fprintf(fl, "\\\\");  break;
			case '\0': fprintf(fl, "\\0"); break;
			case '\'': fprintf(fl, "\\'"); break;
			case '"': fprintf(fl, "\\\""); break;
			case '?': fprintf(fl, "\\?");  break;
			default: fprintf(fl, "%c", ch); break;
		}
	}
	fprintf(fl, "\"");
}

#endif /* PRINTING_UTILITIES_H */
