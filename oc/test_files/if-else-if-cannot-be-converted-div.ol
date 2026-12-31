/**
 * Author: Jack Robbins
 * Give an if-else-if chain that cannot be converted to a conditional move due to exclusion rules
 */


pub fn invalid_if(x:i32) -> i32 {
	declare result:i32;

	//Cannot convert due to division(dangerous operation)
	if(x == 0){
		result = 7;
	} else if(10 / x == 5) {
		result = 3;
	} else {
		result = 11;
	}

	ret result;
}


pub fn main() -> i32 {
	OUNIT: [exit_status = 7]
	ret @invalid_if(0);
}
