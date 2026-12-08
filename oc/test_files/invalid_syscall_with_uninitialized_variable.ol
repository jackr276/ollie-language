/**
 * Author: Jack Robbins
 * Verify that the static analyzer will catch us attempting to syscall with an uninitialized variable
 */

pub fn main() -> i32 {
	declare x:i32;

	//BAD - uninitialized use
	syscall(x, 5, 7, 2, 1);

	OUNIT: [fail_to_compile]
	ret 5;
}
