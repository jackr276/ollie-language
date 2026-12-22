/**
 * Author: Jack Robbins
 * Test the case where we have an inlined function that has a syscall, to verify that we are able to
 * do syscall with inlining
 */


inline fn dummy_fn(syscall_param:u64) -> u64 {
	ret syscall(syscall_param);
}


pub fn main() -> i32 {
	//Should be 17 invalid syscall gives -38
	ret <i32>@dummy_fn(-1) + 55; 
}
