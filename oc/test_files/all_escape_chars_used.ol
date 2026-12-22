/**
 * Author: Jack Robbins
 * This test file tests all escape chars just to be sure that they all work
 */


pub fn main() -> i32 {
	OUNIT: [exit_status = 162]
	ret '\a' + '\b' + '\t' + '\n' + '\v' + '\f' + '\r' + '\\';
}
