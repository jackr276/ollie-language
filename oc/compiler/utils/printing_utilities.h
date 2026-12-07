/**
 * Author: Jack Robbins
 * This header file defines some very basic enums for printing utilities
 */

#ifndef PRINTING_UTITILITIES_H
#define PRINTING_UTITILITIES_H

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

#endif /* PRINTING_UTILITIES_H */
