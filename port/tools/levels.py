"""Lists the acts' addresses for the test host's TW_LEVEL.  usage: levels.py build/game.pkl > build/levels.txt"""
import pickle, re, sys
l = pickle.load(open(sys.argv[1], 'rb'))['labels']
for k in sorted(l):
    if re.fullmatch(r'l[1-8]a[1-6]_\w+act\d', k): print(k[:4], '%x' % l[k])
for k in ('gamestatecredits', 'gamestateendlevelscorescreen'): print(k, '%x' % l[k])
