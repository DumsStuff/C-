// Fibonacci sequence generator in C Aeolian

int main() {
    int n;
    n = scan("How many Fibonacci numbers? ");

    int a = 0;
    int b = 1;
    int i = 0;

    while (i < n) {
        print("{} ", a);
        int next = a + b;
        a = b;
        b = next;
        i++;
    }
    print("\n");
    return 0;
}
