// Simple Addition calculator in C Aeolian

int main() {
   int o;
	int a;
	int b;
	int c;
   o = scan("1 for addition, 2 for subtraction, 3 multipliation, 4 for division.\n");
   switch (o) {
   case 1:
	   a = scan("input a whole number: ");
	   b = scan("input another whole number: ");
	   c = a + b;
      print("The sum is {}\n", c);
   case 2:
      a = scan("input a whole number: ");
	   b = scan("input another whole number: ");
	   c = a - b;
      print("The difference is {}\n", c);
   case 3:
      a = scan("input a whole number: ");
	   b = scan("input another whole number: ");
	   c = a * b;
      print("The product is {}\n", c);
   case 4:
      a = scan("input a whole number: ");
	   b = scan("input another whole number: ");
	   c = a / b;
      print("The quotient is {}\n", c);
	}
   
    }
