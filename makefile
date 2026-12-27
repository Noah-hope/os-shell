CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2

myshell: myshell.o utility.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

myshell.o utility.o: myshell.h

.PHONY: clean
clean:
	$(RM) myshell myshell.o utility.o
