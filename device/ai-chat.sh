#!/bin/sh
# AI backend launcher.
#   ai-chat.sh <prompt-file> <effort 0-3> <stream 0|1>   # ask
#   ai-chat.sh --models                                  # fetch the model list
#   ai-chat.sh --import                                  # api.json -> settings file
#
# The pid written here stays valid because of exec: the shell becomes python,
# so logic_ai_running() / logic_ai_stop() act on the real worker.
SC=/mnt/media_rw/emulated/StoryCam
echo $$ > /tmp/ai.pid
exec python3 "$SC/ai-chat.py" "$@"
