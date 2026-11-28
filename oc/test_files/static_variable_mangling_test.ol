/**
* Author: Jack Robbins
* Test the compiler's ability to mangle static variable names if they match to avoid collisions
*/

pub fn static_var1(x:i32) -> i32 {
	let static my_var:i32 = 5;
	
	ret my_var + x;
}


pub fn static_var2(x:i32) -> i32 {
	let static my_var:i32 = 5;
	
	ret my_var + x;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 33]
	ret @static_var1(11) + @static_var2(12);
}
