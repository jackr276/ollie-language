/**
 * Author: Jack Robbins
 * Validate that we reject a syscall statement with more than 7 parameters
 */

pub fn main() -> i32 {
	//BAD - TOO MANY
	syscall(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);

	OUNIT: [fail_to_compile]
	ret 0;
}
