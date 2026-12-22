/**
 * Author: Jack Robbins
 * Test a basic, harmless system call using getpid()(system call 39)
 */


pub fn get_pid() -> u64 {
	let syscall_number:i32 = 39;
	ret syscall(syscall_number);
}


pub fn main() -> i32 {
	/**
	 * Get the PID out. Can't reliably OUNIT
	 * this because the PID changes every run
	 */
	@get_pid();

	OUNIT: [exit_status = 5]
	ret 5;
}
