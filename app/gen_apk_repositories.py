import os

# These are Alpine's own servers. Unlike the ones upstream iSH uses, they aren't pinned
# to a date.
APK_REPOSITORIES = [
    'https://dl-cdn.alpinelinux.org/alpine/v3.25/main',
    'https://dl-cdn.alpinelinux.org/alpine/v3.25/community',
]

with open(os.path.join(os.environ['BUILT_PRODUCTS_DIR'], os.environ['CONTENTS_FOLDER_PATH'], 'repositories.txt'), 'w') as f:
    for line in APK_REPOSITORIES:
        print(line, file=f)
