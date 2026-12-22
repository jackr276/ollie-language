/**
 * Author: Jack Robbins
 * Test our ability to reject syscalls with non-u64 compatible types
 */

define struct my_struct {
	x:u8[4];
	y:i32[7];
};


pub fn main() -> i32 {
	syscall(0, {[1, 2, 3, 4], [1, 2, 3, 4, 5, 6, 7]});

	OUNIT: [fail_to_compile]
	ret 0;
}
