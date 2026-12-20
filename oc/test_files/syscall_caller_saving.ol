/**
 * Author: Jack Robbins
 * Test a contrived scenario where we need to do syscall caller saving
 */


pub fn syscall_caller_save(x:i32, y:i32) -> i32 {
	//Should be 104
	let result:i32 = x * y * x + y;

	//Syscall with -1 always returns -38 as the code
	let syscall_result:i32 = <i32>syscall(-1);

	ret result + syscall_result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 66]
	ret @syscall_caller_save(5, 4);
}
