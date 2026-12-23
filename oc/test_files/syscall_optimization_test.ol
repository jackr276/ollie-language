/**
 * Author: Jack Robbins
 * Basic test to verify that no syscall ever gets optimized away. These modify external state
 * and as such can never be removed
 */


pub fn main() -> i32 {
	//Get PID, does nothing
	syscall(39);

	OUNIT: [exit_status = 55]
	ret 55;
}
