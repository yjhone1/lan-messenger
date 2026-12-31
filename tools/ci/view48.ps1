param([int]$Client)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$ae=[System.Windows.Automation.AutomationElement]
$scope=[System.Windows.Automation.TreeScope]
$ct=[System.Windows.Automation.ControlType]
$condition=[System.Windows.Automation.PropertyCondition]::new($ae::ProcessIdProperty,$Client)
$treeCondition=[System.Windows.Automation.PropertyCondition]::new($ae::ControlTypeProperty,$ct::Tree)
$itemCondition=[System.Windows.Automation.PropertyCondition]::new($ae::ControlTypeProperty,$ct::TreeItem)
$last=''
while(Get-Process -Id $Client -ErrorAction SilentlyContinue) {
  try {
    $names=@()
    foreach($win in $ae::RootElement.FindAll($scope::Children,$condition)){
      foreach($tree in $win.FindAll($scope::Descendants,$treeCondition)){
        foreach($node in $tree.FindAll($scope::Descendants,$itemCondition)){
          $names+=$node.Current.Name
        }
      }
    }
    $out='UI '+($names -join '|')
    if($last -ne $out){
      $last=$out
      $windows=@($ae::RootElement.FindAll($scope::Children,$condition) | ForEach-Object {$_.Current.ClassName})
      [Console]::WriteLine("TRACE $windows $out")
    }
    [Console]::WriteLine($out)
  } catch { [Console]::WriteLine('ERROR '+$_.Exception.Message) }
  Start-Sleep -Milliseconds 140
}