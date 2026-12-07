/**
 * Author: Jack Robbins
 * Test our ability to reject syscalls with non-u64 compatible types
 */


pub fn main() -> i32 {
	syscall(0, 5.555d);

	OUNIT: [fail_to_compile]
	ret 0;
}
