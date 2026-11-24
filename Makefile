NAME := ircserv
CC := c++
CFLAGS := -Wall -Werror -Wextra -std=c++98 -Iincludes

SRC_DIR := src
OBJ_DIR := obj

SRCS := $(addprefix $(SRC_DIR)/, main.cpp Server.cpp Client.cpp Channel.cpp Message.cpp)
OBJS := $(SRCS:$(SRC_DIR)/%.cpp=$(OBJ_DIR)/%.o)
HDRS := includes/Client.hpp includes/Channel.hpp includes/Server.hpp includes/Message.hpp

all: $(NAME)

$(NAME): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

test: $(NAME)
	python3 tests/test_irc.py ./$(NAME)

clean:
	@rm -rf $(OBJ_DIR)

fclean: clean
	@rm -f $(NAME)

re: fclean all

.PHONY: re fclean clean all test
