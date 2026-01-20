all: procx

procx: procx.c
	gcc procx.c -o procx -lpthread -lrt

clean:
	rm -f procx