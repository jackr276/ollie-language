/**
 * Author: Jack Robbins
 * Validate that we reject a syscall statement with less than 1 parameter
 */

pub fn main() -> i32 {
	//BAD - NOT ENOUGH
	syscall();

	OUNIT: [fail_to_compile]
	ret 0;
}
