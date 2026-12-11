/**
 * Author: Jack Robbins
 * Test the basic case of a system call interacting with a phi function
 */


pub fn syscall_with_phi(x:i32) -> i32 {
	declare param:i32;

	if(x < 5){
		param = 17;
	} else {
		param = -1;
	}

	//Should give back -38 because invalid
	ret <i32>syscall(param) + 45;
}

pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @syscall_with_phi(17);
}
