/**
 * Author: Jack Robbins
 * Test a contrived scenario where we need to do syscall caller saving
 */


pub fn syscall_caller_save(x:i32, y:i32, z:i32, a:i32, b:i32, c:i32) -> i32 {
	let result1:i32 = x + y;
	let result2:i32 = z + a;
	let result3:i32 = b + c;
	let result4:i32 = c + a;
	let result5:i32 = x + z;
	let result6:i32 = b + c;

	//Syscall with -1 always returns -38 as the code
	let syscall_result:i32 = <i32>syscall(-1);

	//Should return (55 + 4) + 0 + 0 + 0 + 55 + 0 + -38 = 76
	ret result1 + result2 + result3 + result4 + result5 + result6 + syscall_result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 76]
	ret @syscall_caller_save(55, 4, 0, 0, 0, 0);
}
