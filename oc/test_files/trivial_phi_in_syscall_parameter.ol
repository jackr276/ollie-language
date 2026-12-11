/**
 * Author: Jack Robbins
 * Test our ability to remove a trivial phi statement from the system call
 * parameter array
 */

pub fn system_call_trivial_phi() -> i32 {
	let decider:i32 = 0;
	declare syscall_num:i32;
	let y:mut i32 = 17;

	/**
	 * Should generate a reducible phi
	 */
	if(decider == 0){
		syscall_num = -1;
		y += 18;
	} else {
		syscall_num = 15;
		y -= 18;
	}

	//Should be invalid so syscall gives -38
	ret <i32>syscall(syscall_num) + 45;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @system_call_trivial_phi();
}
