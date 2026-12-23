/**
 * Author: Jack Robbins
 * 
 * Define all of our general use registers
*/

//Include guards
#ifndef X86_GENPURPOSE_REGISTERS_H
#define X86_GENPURPOSE_REGISTERS_H

#include <sys/types.h>
#include "constants.h"

/**
 * Define the standard x86-64 register table
 */
typedef enum{
	NO_REG_GEN_PURPOSE = 0, //Default is that there's no register used
	RAX,
	RCX,
	RDX,
	RSI,
	RDI,
	R8,
	R9,
	R10,
	R11,
	R12,
	R13,
	R14,
	R15, 
	RBX,
	RBP, //base pointer
	//ALL general purpose registers come first(items 1-15)
	RSP, //Stack pointer
	RIP, //Instruction pointer
} general_purpose_register_t;


/**
 * Is the given general purpose register caller saved?
 */
static inline u_int8_t is_general_purpose_register_caller_saved(general_purpose_register_t reg){
	switch(reg){
		case RAX:
		case RDI:
		case RSI:
		case RDX:
		case RCX:
		case R8:
		case R9:
		case R10:
		case R11:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is the given general purpose register callee saved?
 */
static inline u_int8_t is_general_purpose_register_callee_saved(general_purpose_register_t reg){
	switch(reg){
		case RBX:
		case RBP:
		case R12:
		case R13:
		case R14:
		case R15:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Will the given register be clobbered by a syscall?
 *
 */
static inline u_int8_t is_register_syscall_clobbered(general_purpose_register_t reg){
	switch(reg){
		case RAX:
		case RCX:
		case R11:
			return TRUE;
		default:
			return FALSE;
	}
}

#endif /* X86_GENPURPOSE_REGISTERS_H */
