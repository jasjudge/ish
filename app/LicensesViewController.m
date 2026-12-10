//
//  LicensesViewController.m
//  Shellix
//

#import "LicensesViewController.h"

static NSString *const kCellIdentifier = @"License";

@interface LicensesViewController ()
@property NSArray<NSURL *> *files;
@end

@implementation LicensesViewController

- (instancetype)init {
    if (self = [super initWithStyle:UITableViewStyleGrouped])
        self.title = @"Licenses";
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    [self.tableView registerClass:UITableViewCell.class forCellReuseIdentifier:kCellIdentifier];
    NSArray<NSURL *> *files = [NSBundle.mainBundle URLsForResourcesWithExtension:@"txt" subdirectory:@"Licenses"];
    // The ones that explain everything else go first
    NSArray<NSString *> *first = @[@"Shellix", @"Alpine Linux and included programs", @"GNU General Public License 3", @"GNU General Public License 2"];
    self.files = [files sortedArrayUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) {
        NSString *nameA = [self nameOfFile:a], *nameB = [self nameOfFile:b];
        NSUInteger indexA = [first indexOfObject:nameA], indexB = [first indexOfObject:nameB];
        if (indexA != indexB)
            return indexA < indexB ? NSOrderedAscending : NSOrderedDescending;
        return [nameA localizedCaseInsensitiveCompare:nameB];
    }];
}

- (NSString *)nameOfFile:(NSURL *)file {
    return file.lastPathComponent.stringByDeletingPathExtension;
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
    return self.files.count;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:kCellIdentifier forIndexPath:indexPath];
    cell.textLabel.text = [self nameOfFile:self.files[indexPath.row]];
    cell.textLabel.numberOfLines = 0;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    NSURL *file = self.files[indexPath.row];
    UITextView *textView = [UITextView new];
    textView.editable = NO;
    textView.alwaysBounceVertical = YES;
    textView.dataDetectorTypes = UIDataDetectorTypeLink;
    textView.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    textView.adjustsFontForContentSizeCategory = YES;
    textView.textContainerInset = UIEdgeInsetsMake(16, 12, 16, 12);
    textView.backgroundColor = UIColor.systemBackgroundColor;
    textView.text = [NSString stringWithContentsOfURL:file encoding:NSUTF8StringEncoding error:nil];
    UIViewController *vc = [UIViewController new];
    vc.title = [self nameOfFile:file];
    vc.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    vc.view.backgroundColor = textView.backgroundColor;
    [vc.view addSubview:textView];
    // On iPhone Duo, the status bar and buttons can be on the side
    textView.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [textView.topAnchor constraintEqualToAnchor:vc.view.topAnchor],
        [textView.bottomAnchor constraintEqualToAnchor:vc.view.bottomAnchor],
        [textView.leadingAnchor constraintEqualToAnchor:vc.view.safeAreaLayoutGuide.leadingAnchor],
        [textView.trailingAnchor constraintEqualToAnchor:vc.view.safeAreaLayoutGuide.trailingAnchor],
    ]];
    [self.navigationController pushViewController:vc animated:YES];
}

@end
