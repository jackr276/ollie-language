/**
 * Author: Jack Robbins
 * Test our ability to remove a trivial phi statement from the system call
 * parameter array
 */

pub fn system_call_trivial_phi(x:i32) -> i32 {
	let syscall_num:i32 = -1;
	let y:mut i32 = 17;

	/**
	 * Should generate a reducible phi
	 */
	if(x == 0){
		y += 23;
	} else {
		y -= 17;
	}

	//Should be invalid so syscall gives -38
	ret <i32>syscall(syscall_num) + 45;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @system_call_trivial_phi(5);
}
