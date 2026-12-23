/**
 * Author: Jack Robbins
 * Simple dummy test to verify all of our syscall register allocation precoloring
 */


pub fn main() -> i32 {
	//Should return -38 + 45 = 7
	OUNIT: [exit_status = 7]
	ret <i32>syscall(-1, 1, 2, 3, 4, 5, 6) + 45;
}
