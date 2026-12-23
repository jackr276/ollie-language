/**
 * The simple string module contains the put string utility
 */

$module string;

/**
 * Write a string to the given file descriptor
 */
pub fn write_string(fd:i32, string:char*, length:i32) -> i32 {
	ret <i32>syscall(1, fd, string, length);
}
