CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -O2 -std=c11
LDFLAGS ?=
TARGET   = cpktool
SRCDIR   = src
INCDIR   = include
OBJDIR   = build

SRCS = \
	$(SRCDIR)/main.c      \
	$(SRCDIR)/cpk.c       \
	$(SRCDIR)/utf.c       \
	$(SRCDIR)/utf_write.c \
	$(SRCDIR)/build.c     \
	$(SRCDIR)/io.c        \
	$(SRCDIR)/types.c

OBJS = $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(SRCS))

.PHONY: all clean

all: $(TARGET)

$(OBJDIR):
	mkdir -p $(OBJDIR)

$(TARGET): $(OBJDIR) $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS)

$(OBJDIR)/%.o: $(SRCDIR)/%.c
	$(CC) $(CFLAGS) -I$(INCDIR) -c -o $@ $<

clean:
	rm -rf $(OBJDIR) $(TARGET)
