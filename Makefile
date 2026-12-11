CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -O2
TARGET = vfs
OBJS = main.o disk_io.o ops.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJS)

%.o: %.c vfs.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)